using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading;

namespace Scripting.Managed;

/// <summary>Implemented by a game script to register its module factories during assembly loading.</summary>
public interface IProjectModules
{
    void RegisterModules(GameModules modules);
}

/// <summary>Provides access to the modules owned by the current game session.</summary>
public interface IGameModules
{
    /// <summary>Returns whether this session provides the exact contract T.</summary>
    bool TryGet<T>(out T value) where T : class;

    /// <summary>Returns the module for T, or throws if the session does not provide it.</summary>
    T Get<T>() where T : class;
}

/// <summary>Registers one session factory per exact reference-type contract.</summary>
public sealed class GameModules
{
    private sealed record Registration(Type Contract, Type[] Dependencies, Func<GameModuleInstances, object> Factory);

    private readonly List<Registration> registrations = new();
    private readonly Dictionary<Type, int> registrationOrder = new();
    private Registration[] creationPlan;
    private bool closed;

    internal GameModules() { }

    public void Add<T>(Func<T> factory) where T : class
    {
        ArgumentNullException.ThrowIfNull(factory);
        Register(typeof(T), Array.Empty<Type>(), _ => factory());
    }

    public void Add<T, TDependency>(Func<TDependency, T> factory)
        where T : class where TDependency : class
    {
        ArgumentNullException.ThrowIfNull(factory);
        Register(typeof(T), new[] { typeof(TDependency) }, instances => factory(instances.Get<TDependency>()));
    }

    public void Add<T, TFirst, TSecond>(Func<TFirst, TSecond, T> factory)
        where T : class where TFirst : class where TSecond : class
    {
        ArgumentNullException.ThrowIfNull(factory);
        Register(typeof(T), new[] { typeof(TFirst), typeof(TSecond) },
            instances => factory(instances.Get<TFirst>(), instances.Get<TSecond>()));
    }

    public void Add<T, TFirst, TSecond, TThird>(Func<TFirst, TSecond, TThird, T> factory)
        where T : class where TFirst : class where TSecond : class where TThird : class
    {
        ArgumentNullException.ThrowIfNull(factory);
        Register(typeof(T), new[] { typeof(TFirst), typeof(TSecond), typeof(TThird) },
            instances => factory(instances.Get<TFirst>(), instances.Get<TSecond>(), instances.Get<TThird>()));
    }

    /// <summary>For larger factories, passes the declared dependencies in the supplied order.</summary>
    public void Add<T>(IReadOnlyList<Type> dependencies, Func<IReadOnlyList<object>, T> factory) where T : class
    {
        ArgumentNullException.ThrowIfNull(dependencies);
        ArgumentNullException.ThrowIfNull(factory);
        var contracts = dependencies.ToArray();
        foreach (var contract in contracts)
        {
            if (contract == null || contract.IsValueType || contract.IsPointer || contract.IsByRef ||
                contract.IsFunctionPointer || contract.ContainsGenericParameters)
                throw new ArgumentException($"Invalid game module dependency contract '{contract}'", nameof(dependencies));
        }
        Register(typeof(T), contracts, instances => factory(Array.ConvertAll(contracts, instances.Get)));
    }

    private void Register(Type contract, Type[] dependencies, Func<GameModuleInstances, object> factory)
    {
        lock (registrations)
        {
            if (closed) throw new InvalidOperationException("Game module registration is closed");
            if (!registrationOrder.TryAdd(contract, registrations.Count))
                throw new InvalidOperationException($"Duplicate game module contract '{contract}'");
            registrations.Add(new Registration(contract, dependencies, factory));
        }
    }

    internal void Seal()
    {
        lock (registrations)
        {
            if (closed) throw new InvalidOperationException("Game module registration is closed");
            closed = true;
            try { creationPlan = BuildPlan(); }
            finally
            {
                registrations.Clear();
                registrationOrder.Clear();
            }
        }
    }

    private Registration[] BuildPlan()
    {
        if (registrations.Count == 0) return Array.Empty<Registration>();
        var pending = new int[registrations.Count];
        var dependents = new List<int>[registrations.Count];
        var ready = new PriorityQueue<int, int>();
        for (int index = 0; index < registrations.Count; ++index)
        {
            var registration = registrations[index];
            pending[index] = registration.Dependencies.Length;
            if (pending[index] == 0) ready.Enqueue(index, index);
            foreach (var dependency in registration.Dependencies)
            {
                if (!registrationOrder.TryGetValue(dependency, out int provider))
                    throw new InvalidOperationException($"Missing game module dependency '{dependency}' required by '{registration.Contract}'");
                (dependents[provider] ??= new List<int>()).Add(index);
            }
        }

        var result = new Registration[registrations.Count];
        int count = 0;
        while (ready.TryDequeue(out int index, out _))
        {
            result[count++] = registrations[index];
            if (dependents[index] == null) continue;
            foreach (int dependent in dependents[index])
            {
                if (--pending[dependent] == 0) ready.Enqueue(dependent, dependent);
            }
        }

        if (count < result.Length)
            throw new InvalidOperationException($"Game module dependency cycle: {DescribeCycle(pending)}");
        return result;
    }

    private string DescribeCycle(int[] pending)
    {
        int index = Array.FindIndex(pending, count => count > 0);
        var path = new List<Type>();
        var positions = new Dictionary<int, int>();
        // Every remaining module has a remaining dependency. Follow these until one repeats.
        while (positions.TryAdd(index, path.Count))
        {
            var registration = registrations[index];
            path.Add(registration.Contract);
            var dependency = Array.Find(registration.Dependencies, type => pending[registrationOrder[type]] > 0);
            index = registrationOrder[dependency];
        }
        path.Add(registrations[index].Contract);
        return string.Join(" -> ", path.Skip(positions[index]));
    }

    internal GameModuleInstances Create()
    {
        Registration[] plan;
        lock (registrations)
            plan = creationPlan ?? throw new InvalidOperationException("Game module creation plan is unavailable");
        if (plan.Length == 0) return GameModuleInstances.Empty;

        var instances = new GameModuleInstances();
        try
        {
            foreach (var registration in plan)
            {
                object instance;
                try { instance = registration.Factory(instances); }
                catch (Exception e)
                {
                    throw new InvalidOperationException($"Game module factory for '{registration.Contract}' failed: {e.Message}", e);
                }
                if (instance == null)
                    throw new InvalidOperationException($"Game module factory for '{registration.Contract}' returned null");
                instances.Add(registration.Contract, instance);
            }
            return instances;
        }
        catch
        {
            instances.Dispose();
            throw;
        }
    }

    internal void Retire()
    {
        lock (registrations)
        {
            closed = true;
            creationPlan = null;
            registrations.Clear();
            registrationOrder.Clear();
        }
    }
}

internal sealed class GameModuleInstances : IGameModules, IDisposable
{
    internal static readonly GameModuleInstances Empty = new();

    // Published only after construction. Drop the whole index at teardown so
    // concurrent readers never contend on a lock or see a mutating dictionary.
    private Dictionary<Type, object> instances = new();
    private readonly List<(Type Contract, IDisposable Owner)> owners = new();
    private readonly HashSet<IDisposable> trackedOwners = new(ReferenceEqualityComparer.Instance);

    // Only called by Create before it publishes this session's modules.
    internal void Add(Type contract, object value)
    {
        instances.Add(contract, value);
        if (value is IDisposable owner && trackedOwners.Add(owner)) owners.Add((contract, owner));
    }

    public bool TryGet<T>(out T value) where T : class
    {
        var index = Volatile.Read(ref instances);
        value = index != null && index.TryGetValue(typeof(T), out var instance) ? (T)instance : null;
        return value != null;
    }

    public T Get<T>() where T : class => (T)Get(typeof(T));

    internal object Get(Type contract)
    {
        var index = Volatile.Read(ref instances);
        if (index != null && index.TryGetValue(contract, out var instance)) return instance;
        throw new KeyNotFoundException($"Game module contract '{contract}' is unavailable in this session");
    }

    public void Dispose()
    {
        if (ReferenceEquals(this, Empty) || Interlocked.Exchange(ref instances, null) == null) return;

        for (int i = owners.Count - 1; i >= 0; --i)
        {
            var (contract, owner) = owners[i];
            try { owner.Dispose(); }
            catch (Exception e) { Host.LogFromEditor($"Game module '{contract}' disposal failed: {e.Message}"); }
        }
        owners.Clear();
        trackedOwners.Clear();
    }
}
