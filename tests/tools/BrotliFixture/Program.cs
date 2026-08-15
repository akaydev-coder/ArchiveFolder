using System.IO.Compression;

if (args.Length != 2)
{
    Console.Error.WriteLine("usage: BrotliFixture <source> <destination>");
    return 2;
}

await using FileStream input = File.OpenRead(args[0]);
await using FileStream output = new(args[1], FileMode.Create, FileAccess.Write,
    FileShare.None);
await using BrotliStream compressor = new(output, CompressionLevel.SmallestSize,
    leaveOpen: false);
await input.CopyToAsync(compressor);
return 0;
