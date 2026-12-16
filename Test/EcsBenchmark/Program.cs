using System.Globalization;
using System.Runtime.InteropServices;

namespace EcsBenchmark;

internal static class Program
{
    private static int Main(string[] args)
    {
        bool writeback = args.Length == 3 && args[1] == "--writeback";
        bool projection = args.Length == 3 && args[1] == "--projection";
        if (!writeback && !projection && (args.Length is < 1 or > 2 || (args.Length == 2 && args[1] != "--verify-only")))
        {
            Console.Error.WriteLine("Usage: EcsBenchmark <WorkerTestHost.dll> [--verify-only | --writeback scan|lookup|row|batch|adaptive | --projection full|selected]");
            return 2;
        }

        CultureInfo.CurrentCulture = CultureInfo.InvariantCulture;
        using var pool = new WorkerPool(args[0], 4);
        if (projection)
        {
            ProjectionAudit.Run(pool, args[2]);
            return 0;
        }
        if (writeback)
        {
            WritebackAudit.Run(pool, args[2]);
            return 0;
        }
        Console.WriteLine($"Runtime: {RuntimeInformation.FrameworkDescription}, {RuntimeInformation.OSDescription}, " +
            $"{RuntimeInformation.ProcessArchitecture}, logical CPUs available: {Environment.ProcessorCount}, " +
            $"native workers: {pool.Count}");
        Console.WriteLine();
        Acceptance.Run(pool);
        Benchmark.Run(verifyOnly: args.Length == 2);
        return 0;
    }
}
