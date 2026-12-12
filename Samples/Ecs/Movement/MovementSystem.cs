using Cascaded.Ecs;

namespace EcsGame;

public readonly record struct Position(float X, float Y, float Z);
public readonly record struct Velocity(float X, float Y, float Z);

public sealed class MovementSystem(World world)
{
    public void Step(float deltaSeconds)
    {
        world.Query<Position, Velocity>(
            (Entity _, ref Position position, in Velocity velocity) =>
                position = Integrate(in position, in velocity, deltaSeconds));
    }

    internal static Position Integrate(in Position position, in Velocity velocity, float deltaSeconds) =>
        new(position.X + velocity.X * deltaSeconds,
            position.Y + velocity.Y * deltaSeconds,
            position.Z + velocity.Z * deltaSeconds);
}
