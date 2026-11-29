//! Discovered automatically by the root build; do not register this file.
const std = @import("std");
const shelf = @import("pulse_shelf");

test "discovered shelf root sees the common geometry API" {
    const config: shelf.geometry.dual.Config = .{};
    try std.testing.expect(config.valid());
    const layout = shelf.geometry.dual.Layout.compute(&config, 1000).?;
    try std.testing.expectEqual(@as(?usize, shelf.geometry.dual.center_slot), layout.hit(0, 0));
}
