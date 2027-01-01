using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using System.Threading;
using System.Threading.Tasks;

namespace Scripting.Managed
{
    public sealed class ScriptExecutor
    {
        private static long sequence;
        internal readonly ulong Lane = (ulong)Interlocked.Increment(ref sequence);
        internal readonly ScriptTaskScope Owner;
        internal ScriptExecutor(ScriptTaskScope owner) { Owner = owner; }
    }

    /// <summary>One activation of a scene. Worker computations own their input snapshots.</summary>
    public sealed class ScriptTaskScope
    {
        private readonly object admission = new();
        private readonly CancellationTokenSource lifetime = new();
        internal readonly object DataGate;
        internal readonly ScriptWorkGroup WorkGroup;
        internal ScriptTaskScope(object dataGate) : this(dataGate, GameAssembly.WorkGroup) { }
        internal ScriptTaskScope(object dataGate, ScriptWorkGroup owner)
        {
            DataGate = dataGate;
            WorkGroup = owner;
        }
        public CancellationToken Token => lifetime.Token;
        public ScriptExecutor CreateSerialExecutor() => new(this);

        /// <summary>Queue the next synchronous segment on the host's main thread.</summary>
        public ScriptSwitch SwitchToMainThread(CancellationToken token = default)
            => new(this, true, null, token);

        /// <summary>Queue the next synchronous segment on any engine background worker.</summary>
        public ScriptSwitch SwitchToWorker(CancellationToken token = default)
            => new(this, false, null, token);

        /// <summary>Queue the next synchronous segment on this activation's serial executor.</summary>
        public ScriptSwitch SwitchTo(ScriptExecutor executor, CancellationToken token = default)
        {
            ArgumentNullException.ThrowIfNull(executor);
            if (executor.Owner != this)
                throw new ArgumentException("Executor belongs to another scene activation.", nameof(executor));
            return new(this, false, executor, token);
        }

        // Registration is serialized with Close. Publishing and invoking the
        // continuation must not require the activation or admission lock.
        internal void PostContinuation(bool main, ScriptExecutor executor, Action resume)
        {
            ArgumentNullException.ThrowIfNull(resume);
            if (executor != null && (main || executor.Owner != this))
                throw new ArgumentException("Expected a serial executor from this activation.", nameof(executor));
            ScriptTaskBridge.Submission submission;
            lock (admission)
            {
                Token.ThrowIfCancellationRequested();
                submission = ScriptTaskBridge.Register(main, executor?.Lane ?? 0, resume, WorkGroup);
            }
            submission.Publish();
        }

        internal void Close()
        {
            lock (DataGate)
            lock (admission)
            {
                if (!Token.IsCancellationRequested)
                    ScriptTaskBridge.Track(lifetime.CancelAsync(), WorkGroup);
            }
        }

        /// <summary>Apply a short, synchronous update while this activation is live.</summary>
        public bool TryCommit(Action update)
        {
            ArgumentNullException.ThrowIfNull(update);
            foreach (var step in update.GetInvocationList())
                if (step.Method.IsDefined(typeof(AsyncStateMachineAttribute), false))
                    throw new ArgumentException("Scene commits must complete synchronously.", nameof(update));
            lock (DataGate)
            {
                if (Token.IsCancellationRequested) return false;
                update();
                return true;
            }
        }

        private static void RequireSynchronous<T>()
        {
            var type = typeof(T);
            if (typeof(Task).IsAssignableFrom(type) || type == typeof(ValueTask) ||
                (type.IsGenericType && type.GetGenericTypeDefinition() == typeof(ValueTask<>)))
                throw new ArgumentException("Engine worker delegates must return a synchronous result.");
        }

        public Task<T> RunAsync<T>(Func<CancellationToken,T> work, ScriptExecutor executor = null,
                                   CancellationToken token = default)
        {
            ArgumentNullException.ThrowIfNull(work);
            RequireSynchronous<T>();
            if (executor != null && executor.Owner != this)
                throw new ArgumentException("Executor belongs to another scene activation.", nameof(executor));
            lock (admission)
            {
                if (Token.IsCancellationRequested) return Task.FromCanceled<T>(Token);
                if (token.IsCancellationRequested) return Task.FromCanceled<T>(token);
                var linked = CancellationTokenSource.CreateLinkedTokenSource(Token, token);
                var ct = linked.Token;
                var done = new TaskCompletionSource<T>(TaskCreationOptions.RunContinuationsAsynchronously);
                try
                {
                    ScriptTaskBridge.Post(executor?.Lane ?? 0, () =>
                    {
                        try
                        {
                            Token.ThrowIfCancellationRequested();
                            token.ThrowIfCancellationRequested();
                            ct.ThrowIfCancellationRequested();
                            T value = work(ct);
                            Token.ThrowIfCancellationRequested();
                            token.ThrowIfCancellationRequested();
                            ct.ThrowIfCancellationRequested();
                            done.TrySetResult(value);
                        }
                        catch (OperationCanceledException ex) when (ex.CancellationToken.IsCancellationRequested &&
                            (ex.CancellationToken == ct || ex.CancellationToken == Token || ex.CancellationToken == token))
                        { done.TrySetCanceled(ex.CancellationToken); }
                        catch (Exception ex) { done.TrySetException(ex); }
                        finally { linked.Dispose(); }
                    }, WorkGroup);
                }
                catch (Exception ex)
                {
                    linked.Dispose();
                    done.TrySetException(ex);
                }
                return done.Task;
            }
        }

        /// <summary>The caller keeps the snapshot stable until completion. Output order matches input order.</summary>
        public Task<TResult[]> ParallelMapAsync<T,TResult>(IReadOnlyList<T> snapshot,
            Func<T,CancellationToken,TResult> map, CancellationToken token = default)
        {
            ArgumentNullException.ThrowIfNull(snapshot);
            ArgumentNullException.ThrowIfNull(map);
            RequireSynchronous<TResult>();
            int length = snapshot.Count;
            lock (admission)
            {
                if (Token.IsCancellationRequested) return Task.FromCanceled<TResult[]>(Token);
                if (token.IsCancellationRequested) return Task.FromCanceled<TResult[]>(token);
                if (length == 0) return Task.FromResult(Array.Empty<TResult>());
                var operation = MapBlocks(snapshot, length, map, token);
                ScriptTaskBridge.Track(operation, WorkGroup);
                return operation;
            }
        }

        /// <summary>
        /// 通用分块并行执行原语（ANIM-02 D4）：复用引擎原生 Worker 池（ScriptTaskBridge）与场景取消生命周期，
        /// 直接回调 <c>body(startInclusive, endExclusive, ct)</c> 写入调用方预分配缓冲，消除每帧结果数组分配。
        /// </summary>
        public void ParallelFor(int count, Action<int, int, CancellationToken> body, CancellationToken token = default)
        {
            ArgumentNullException.ThrowIfNull(body);
            if (count <= 0) return;

            Token.ThrowIfCancellationRequested();
            token.ThrowIfCancellationRequested();

            int workerCapacity = ScriptTaskBridge.Capacity;
            if (count == 1 || workerCapacity <= 1)
            {
                using var inlineCts = CancellationTokenSource.CreateLinkedTokenSource(Token, token);
                body(0, count, inlineCts.Token);
                return;
            }

            int blockCount = Math.Min(count, workerCapacity);
            int blockSize = 1 + (count - 1) / blockCount;
            using var batch = CancellationTokenSource.CreateLinkedTokenSource(Token, token);
            var tasks = new List<Task>(blockCount);
            Exception firstFault = null;

            for (int block = 0; block < blockCount; ++block)
            {
                long offset = (long)block * blockSize;
                if (offset >= count) break;
                int start = (int)offset;
                int end = (int)Math.Min(count, offset + blockSize);
                tasks.Add(RunAsync(ct =>
                {
                    try
                    {
                        body(start, end, ct);
                        return true;
                    }
                    catch (OperationCanceledException ex) when (ex.CancellationToken.IsCancellationRequested &&
                        (ex.CancellationToken == ct || ex.CancellationToken == Token || ex.CancellationToken == token))
                    {
                        throw;
                    }
                    catch (Exception ex)
                    {
                        Interlocked.CompareExchange(ref firstFault, ex, null);
                        try { batch.Cancel(); }
                        catch (AggregateException cancelError) { ex.Data["CancellationCallbackError"] = cancelError; }
                        throw;
                    }
                }, token: batch.Token));
            }

            Task all = Task.WhenAll(tasks);
            try
            {
                all.GetAwaiter().GetResult();
            }
            catch (Exception) when (firstFault != null)
            {
                System.Runtime.ExceptionServices.ExceptionDispatchInfo.Capture(firstFault).Throw();
            }
        }

        private Task<TResult[]> MapBlocks<T,TResult>(IReadOnlyList<T> input, int length,
            Func<T,CancellationToken,TResult> map, CancellationToken token)
        {
            var batch = CancellationTokenSource.CreateLinkedTokenSource(Token, token);
            var result = new TResult[length];
            int count = Math.Min(result.Length, Math.Max(1, ScriptTaskBridge.Capacity));
            int blockSize = 1 + (result.Length - 1) / count;
            var blocks = new List<Task>(count);
            Exception firstFault = null;
            for (int block = 0; block < count && !batch.IsCancellationRequested; ++block)
            {
                long offset = (long)block * blockSize;
                if (offset >= result.Length) break;
                int start = (int)offset;
                int end = (int)Math.Min(result.Length, offset + blockSize);
                blocks.Add(RunAsync(ct =>
                {
                    try
                    {
                        for (int i = start; i < end; ++i)
                        {
                            ct.ThrowIfCancellationRequested();
                            result[i] = map(input[i], ct);
                        }
                        return true;
                    }
                    catch (OperationCanceledException ex) when (ex.CancellationToken.IsCancellationRequested &&
                        (ex.CancellationToken == ct || ex.CancellationToken == Token || ex.CancellationToken == token))
                    {
                        throw;
                    }
                    catch (Exception ex)
                    {
                        Interlocked.CompareExchange(ref firstFault, ex, null);
                        // A user cancellation handler can itself throw; preserve the original map failure.
                        try { batch.Cancel(); }
                        catch (AggregateException cancelError) { ex.Data["CancellationCallbackError"] = cancelError; }
                        throw;
                    }
                }, token: batch.Token));
            }
            var parent = new TaskCompletionSource<TResult[]>(TaskCreationOptions.RunContinuationsAsynchronously);
            Task.WhenAll(blocks).ContinueWith(all =>
            {
                if (all.IsFaulted) parent.TrySetException(all.Exception.InnerExceptions);
                else if (firstFault != null) parent.TrySetException(firstFault);
                else if (all.IsCanceled || batch.IsCancellationRequested) parent.TrySetCanceled(batch.Token);
                else parent.TrySetResult(result);
                batch.Dispose();
            }, CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);
            return parent.Task;
        }
    }
}
