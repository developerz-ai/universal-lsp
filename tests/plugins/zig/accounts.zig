const std = @import("std");
const repo = @import("repo.zig");

pub const default_region = "eu";

pub const Region = enum {
    eu,
    us,
};

pub const Account = struct {
    id: u32,
    name: []const u8,

    pub fn init(id: u32, name: []const u8) Account {
        return .{ .id = id, .name = name };
    }

    pub fn greet(self: Account, writer: anytype) !void {
        try writer.print("hi {s}\n", .{displayName(self)});
    }
};

const Shape = union(enum) {
    circle: f32,
    square: f32,
};

fn displayName(account: Account) []const u8 {
    return account.name;
}

pub fn region() []const u8 {
    return std.posix.getenv("SHOP_REGION") orelse default_region;
}

pub fn main() !void {
    const account = Account.init(1, "ada");
    try account.greet(std.io.getStdOut().writer());
    _ = repo.find(account.id);
}

test "display name is the account name" {
    const account = Account.init(1, "ada");
    try std.testing.expectEqualStrings("ada", displayName(account));
}
