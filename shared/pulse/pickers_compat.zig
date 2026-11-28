//! Optional `pulse.pickers` V1 wrapper backed by the pinned v1.0.62 SDK.
//! Hosts older than 1.0.61 return unavailable from queryOptional and degrade gracefully.
const std = @import("std");
const raw = @import("pulse_raw");
const abi = @import("pulse_abi");

pub const name: []const u8 = raw.PULSE_PICKERS_INTERFACE_NAME;
pub const version: u32 = raw.PULSE_PICKERS_VERSION_1;
pub const accepted: u32 = raw.PULSE_PICKER_ACCEPTED;
pub const cancelled: u32 = raw.PULSE_PICKER_CANCELLED;
pub const failed: u32 = raw.PULSE_PICKER_FAILED;

pub const Request = raw.PulsePickFoldersRequest;
pub const OpenFilesRequest = raw.PulseOpenFilesRequest;
pub const Filter = raw.PulsePickerFilter;
pub const Result = raw.PulsePickerResult;
pub const Callback = raw.PulsePickerResultFn;
pub const Table = raw.PulsePickersV1;

pub fn folderRequest(title: []const u8, ok_label: []const u8) Request {
    return .{
        .size = @sizeOf(Request),
        .flags = raw.PULSE_PICKER_FLAG_NONE,
        .title = abi.view(title),
        .ok_label = abi.view(ok_label),
    };
}

pub fn openFileRequest(title: []const u8, ok_label: []const u8, filters: []const Filter) OpenFilesRequest {
    return .{
        .size = @sizeOf(OpenFilesRequest),
        .flags = raw.PULSE_PICKER_FLAG_NONE,
        .default_filter_index = 0,
        .filter_count = @intCast(filters.len),
        .title = abi.view(title),
        .ok_label = abi.view(ok_label),
        .filters = if (filters.len == 0) null else filters.ptr,
    };
}

pub fn filter(label: []const u8, pattern: []const u8) Filter {
    return .{
        .size = @sizeOf(Filter),
        .label = abi.view(label),
        .pattern = abi.view(pattern),
    };
}

comptime {
    if (@sizeOf(usize) == 8) {
        std.debug.assert(@sizeOf(Filter) == 40);
        std.debug.assert(@sizeOf(Request) == 56);
        std.debug.assert(@sizeOf(OpenFilesRequest) == 72);
        std.debug.assert(@offsetOf(OpenFilesRequest, "filters") == 64);
        std.debug.assert(@sizeOf(Result) == 64);
        std.debug.assert(@offsetOf(Result, "paths") == 24);
        std.debug.assert(@offsetOf(Result, "error") == 48);
        std.debug.assert(@sizeOf(Table) == 56);
        std.debug.assert(@offsetOf(Table, "open_files") == 16);
        std.debug.assert(@offsetOf(Table, "pick_folders") == 32);
        std.debug.assert(@offsetOf(Table, "cancel") == 48);
    }
}

test "official picker requests initialize ABI sizes and filters" {
    const req = folderRequest("Select folder", "Select");
    try std.testing.expectEqual(@as(u32, @sizeOf(Request)), req.size);
    const filters = [_]Filter{
        filter("Pet archives (*.zip;*.gif;*.png)", "*.zip;*.gif;*.png"),
        filter("All files (*.*)", "*.*"),
    };
    const file_req = openFileRequest("Select pet file", "Select", &filters);
    try std.testing.expectEqual(@as(u32, @sizeOf(OpenFilesRequest)), file_req.size);
    try std.testing.expectEqual(@as(u32, 2), file_req.filter_count);
    try std.testing.expectEqual(@as(u32, @sizeOf(Filter)), filters[0].size);
}
