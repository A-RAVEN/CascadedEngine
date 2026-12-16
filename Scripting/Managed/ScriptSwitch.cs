using System;
using System.Runtime.CompilerServices;
using System.Runtime.ExceptionServices;
using System.Threading;

namespace Scripting.Managed;

/// <summary>
/// Await to select where the next synchronous segment runs. A later ordinary
/// await has its own scheduling rules. Failure and cancellation grant no affinity.
/// </summary>
public readonly struct ScriptSwitch
{
    private readonly ScriptTaskScope scope;
    private readonly bool main;
    private readonly ScriptExecutor executor;
    private readonly CancellationToken token;

    internal ScriptSwitch(ScriptTaskScope scope, bool main, ScriptExecutor executor, CancellationToken token)
    {
        this.scope = scope;
        this.main = main;
        this.executor = executor;
        this.token = token;
    }

    public Awaiter GetAwaiter() => scope == null
        ? throw new InvalidOperationException("Uninitialized script switch.")
        : new Awaiter(this);

    // Separate registration state lets the same switch description be awaited
    // more than once without leaking a rejected submission to the next await.
    public sealed class Awaiter : INotifyCompletion
    {
        private readonly ScriptSwitch request;
        private ExceptionDispatchInfo failure;

        internal Awaiter(ScriptSwitch request) => this.request = request;

        public bool IsCompleted => request.scope.Token.IsCancellationRequested ||
            request.token.IsCancellationRequested;

        public void OnCompleted(Action continuation)
        {
            ArgumentNullException.ThrowIfNull(continuation);
            try
            {
                request.scope.PostContinuation(request.main, request.executor, continuation);
            }
            catch (Exception error)
            {
                // A rejected request has no queued callback. Resume its failure
                // path here so the state machine observes the error in GetResult.
                failure = ExceptionDispatchInfo.Capture(error);
                continuation();
            }
        }

        public void GetResult()
        {
            request.scope.Token.ThrowIfCancellationRequested();
            request.token.ThrowIfCancellationRequested();
            failure?.Throw();
        }
    }
}
