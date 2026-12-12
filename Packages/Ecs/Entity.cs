namespace Cascaded.Ecs;

/// <summary>A runtime handle to one generation of a slot in a world.</summary>
public readonly record struct Entity
{
    internal Entity(long worldIdentity, int slot, uint generation)
    {
        WorldIdentity = worldIdentity;
        Slot = slot;
        Generation = generation;
    }

    internal long WorldIdentity { get; }
    public int Slot { get; }
    internal uint Generation { get; }
}
