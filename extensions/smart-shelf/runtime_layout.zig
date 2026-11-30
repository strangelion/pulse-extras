//! Bounded declarative layout for owned native panels/settings tabs.
//! Four optional cells, stack or two-column grid; no arbitrary callbacks.
const std = @import("std");
const ui = @import("pulse_ui_model");
const abi = @import("pulse_abi");
const mask: u32 = 0x3fffffff;
pub const Layout = struct {
    grid: bool = false,
    cells: [4]u32 = @splat(0),

    pub fn call(self: *Layout, method: []const u8, arg: u32) bool {
        if (std.mem.eql(u8, method, "layout")) {
            if (arg > 1) return false;
            self.grid = arg == 1;
            return true;
        }
        if (method.len != 6 or !std.mem.startsWith(u8, method, "cell.") or method[5] < '0' or method[5] > '3') return false;
        const kind = arg >> 30;
        if ((kind == 0 and arg != 0) or (kind == 3 and arg & mask > 100)) return false;
        self.cells[method[5] - '0'] = arg;
        return true;
    }
};

pub const Frame = struct {
    tree: ui.Tree,
    root: ui.Node,
    children: [4]ui.Node,
    cells: [4]ui.Node,
    labels: [5][64]u8,
    commands: [1]abi.StringView,

    pub fn build(self: *Frame, title: []const u8, command: []const u8, scalar: ?u32, layout: Layout) void {
        self.root = ui.node(ui.NodeKind.stack);
        self.root.id = abi.view("shelf.lua.root");
        self.children[0] = ui.text(title);
        self.children[0].id = abi.view("shelf.lua.title");
        self.children[1] = ui.button("Run action / 运行此动作", command);
        self.children[1].id = abi.view("shelf.lua.button");
        var count: usize = 2;
        if (scalar) |value| {
            self.children[count] = ui.text(std.fmt.bufPrint(&self.labels[4], "Value / 数值: {d}", .{value}) catch unreachable);
            self.children[count].id = abi.view("shelf.lua.value");
            count += 1;
        }
        const ids = [_][]const u8{ "shelf.lua.cell.0", "shelf.lua.cell.1", "shelf.lua.cell.2", "shelf.lua.cell.3" };
        var n: usize = 0;
        for (layout.cells, 0..) |cell, slot| {
            if (cell == 0) continue;
            const kind = cell >> 30;
            const value = cell & mask;
            const label = std.fmt.bufPrint(&self.labels[slot], "Slot {d}: {d}", .{ slot, value }) catch unreachable;
            self.cells[n] = switch (kind) {
                1 => ui.text(label),
                2 => ui.node(ui.NodeKind.badge),
                3 => ui.node(ui.NodeKind.progress),
                else => unreachable,
            };
            self.cells[n].id = abi.view(ids[slot]);
            if (kind == 2) self.cells[n].text = .{ .present = 1, .value = abi.view(label) };
            if (kind == 3) {
                self.cells[n].value = .{ .present = 1, .value = @intCast(value) };
                self.cells[n].text = .{ .present = 1, .value = abi.view(label) };
            }
            n += 1;
        }
        if (n != 0) {
            self.children[count] = ui.node(if (layout.grid) ui.NodeKind.grid else ui.NodeKind.stack);
            self.children[count].id = abi.view("shelf.lua.cells");
            if (layout.grid) self.children[count].columns = .{ .present = 1, .value = 2 };
            ui.withChildren(&self.children[count], self.cells[0..n]);
            count += 1;
        }
        ui.withChildren(&self.root, self.children[0..count]);
        self.commands[0] = abi.view(command);
        self.tree = std.mem.zeroes(ui.Tree);
        self.tree.size = @sizeOf(ui.Tree);
        self.tree.root = &self.root;
        self.tree.commands = &self.commands;
        self.tree.command_count = 1;
    }
};

test "layout bounds, distinct cell IDs and host tree" {
    var model: Layout = .{};
    try std.testing.expect(model.call("layout", 1));
    try std.testing.expect(!model.call("layout", 2));
    try std.testing.expect(model.call("cell.0", 0x40000000 | 42));
    try std.testing.expect(model.call("cell.2", 0xc0000000 | 75));
    try std.testing.expect(!model.call("cell.2", 0xc0000000 | 101));
    try std.testing.expect(!model.call("cell.4", 0));
    var frame: Frame = undefined;
    frame.build("Test", "run", 0, model);
    try std.testing.expectEqual(@as(u32, 4), frame.root.children.count);
    try std.testing.expectEqual(ui.NodeKind.grid, frame.children[3].type);
    try std.testing.expectEqual(@as(u32, 2), frame.children[3].children.count);
    try std.testing.expectEqual(ui.NodeKind.progress, frame.cells[1].type);
    try std.testing.expectEqualStrings("shelf.lua.cell.2", abi.slice(frame.cells[1].id).?);
}
