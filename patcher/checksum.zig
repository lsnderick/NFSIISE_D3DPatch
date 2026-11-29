const Sha256 = @import("std").crypto.hash.sha2.Sha256;

export fn checksum(bytes: [*]const u8, length: usize, digest: *[32]u8) callconv(.C) void {
    Sha256.hash(bytes[0..length], digest, .{});
}
