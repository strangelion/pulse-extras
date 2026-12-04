//! Privacy-first opt-in weather job for Smart Shelf Dynamic Island.
//! Uses a fixed compile-time city coordinate table (never auto-geolocates) and
//! fetches only from allowlisted `api.open-meteo.com` on a background host task.
const std = @import("std");
const builtin = @import("builtin");
const raw = @import("pulse_raw");
const profile = @import("profile.zig");

pub const City = struct {
    name: []const u8,
    lat: []const u8,
    lon: []const u8,
};

pub const cities = [profile.weather_city_count]City{
    .{ .name = "北京", .lat = "39.90", .lon = "116.41" },
    .{ .name = "上海", .lat = "31.23", .lon = "121.47" },
    .{ .name = "深圳", .lat = "22.54", .lon = "114.06" },
    .{ .name = "广州", .lat = "23.13", .lon = "113.26" },
    .{ .name = "杭州", .lat = "30.27", .lon = "120.15" },
    .{ .name = "成都", .lat = "30.57", .lon = "104.07" },
    .{ .name = "东京", .lat = "35.68", .lon = "139.65" },
    .{ .name = "新加坡", .lat = "1.35", .lon = "103.82" },
    .{ .name = "伦敦", .lat = "51.51", .lon = "-0.13" },
    .{ .name = "纽约", .lat = "40.71", .lon = "-74.01" },
    .{ .name = "旧金山", .lat = "37.77", .lon = "-122.42" },
    .{ .name = "悉尼", .lat = "-33.87", .lon = "151.21" },
    .{ .name = "南京", .lat = "32.06", .lon = "118.80" },
    .{ .name = "武汉", .lat = "30.59", .lon = "114.31" },
    .{ .name = "西安", .lat = "34.34", .lon = "108.94" },
    .{ .name = "重庆", .lat = "29.56", .lon = "106.55" },
    .{ .name = "台北", .lat = "25.03", .lon = "121.57" },
    .{ .name = "香港", .lat = "22.32", .lon = "114.17" },
    .{ .name = "首尔", .lat = "37.57", .lon = "126.98" },
    .{ .name = "大阪", .lat = "34.69", .lon = "135.50" },
    .{ .name = "曼谷", .lat = "13.76", .lon = "100.50" },
    .{ .name = "柏林", .lat = "52.52", .lon = "13.41" },
    .{ .name = "巴黎", .lat = "48.86", .lon = "2.35" },
    .{ .name = "多伦多", .lat = "43.65", .lon = "-79.38" },
};

pub const Reading = struct {
    temp_c: i32,
    wmo_code: u32,
    feels_c: ?i32 = null,
    humidity_pct: ?u32 = null,
};

pub fn iconForWmo(code: u32) []const u8 {
    return switch (code) {
        0 => "☀",
        1, 2 => "⛅",
        3 => "☁",
        45, 48 => "🌫",
        51, 53, 55, 56, 57, 61, 63, 65, 66, 67, 80, 81, 82 => "🌧",
        71, 73, 75, 77, 85, 86 => "❄",
        95, 96, 99 => "⛈",
        else => "☁",
    };
}

pub fn formatBadge(city_index: u32, reading: Reading, out: []u8) []const u8 {
    const city = if (city_index < cities.len) cities[city_index].name else cities[0].name;
    return std.fmt.bufPrint(out, "{s} {s} {d}°C", .{ city, iconForWmo(reading.wmo_code), reading.temp_c }) catch "";
}

pub fn formatDetail(city_index: u32, reading: Reading, out: []u8) []const u8 {
    const city = if (city_index < cities.len) cities[city_index].name else cities[0].name;
    if (reading.feels_c != null and reading.humidity_pct != null) {
        return std.fmt.bufPrint(out, "{s} {s} {d}°C · 体感 {d}°C · 湿度 {d}%", .{
            city,
            iconForWmo(reading.wmo_code),
            reading.temp_c,
            reading.feels_c.?,
            reading.humidity_pct.?,
        }) catch "";
    }
    return formatBadge(city_index, reading, out);
}

/// Parse bounded Open-Meteo `current` JSON snippet without heap allocation.
pub fn parseOpenMeteo(body: []const u8) ?Reading {
    const current_idx = std.mem.indexOf(u8, body, "\"current\"") orelse return null;
    const after_current = body[current_idx..];
    const brace = std.mem.indexOfScalar(u8, after_current, '{') orelse return null;
    const section = after_current[brace..];
    const temp = parseJsonNumber(section, "\"temperature_2m\"") orelse return null;
    const code = parseJsonNumber(section, "\"weather_code\"") orelse return null;
    if (!std.math.isFinite(temp) or temp < -99.0 or temp > 99.0) return null;
    if (!std.math.isFinite(code) or code < 0.0 or code > 99.0) return null;
    var feels_c: ?i32 = null;
    if (parseJsonNumber(section, "\"apparent_temperature\"")) |f| {
        if (std.math.isFinite(f) and f >= -99.0 and f <= 99.0) feels_c = @intFromFloat(@round(f));
    }
    var humidity_pct: ?u32 = null;
    if (parseJsonNumber(section, "\"relative_humidity_2m\"")) |h| {
        if (std.math.isFinite(h) and h >= 0.0 and h <= 100.0) humidity_pct = @intFromFloat(@round(h));
    }
    return .{
        .temp_c = @intFromFloat(@round(temp)),
        .wmo_code = @intFromFloat(@round(code)),
        .feels_c = feels_c,
        .humidity_pct = humidity_pct,
    };
}

fn parseJsonNumber(section: []const u8, key: []const u8) ?f64 {
    const pos = std.mem.indexOf(u8, section, key) orelse return null;
    var rest = section[pos + key.len ..];
    const colon = std.mem.indexOfScalar(u8, rest, ':') orelse return null;
    rest = rest[colon + 1 ..];
    while (rest.len > 0 and (rest[0] == ' ' or rest[0] == '\t' or rest[0] == '\r' or rest[0] == '\n')) {
        rest = rest[1..];
    }
    var end: usize = 0;
    while (end < rest.len) : (end += 1) {
        const c = rest[end];
        if ((c >= '0' and c <= '9') or c == '-' or c == '+' or c == '.') continue;
        break;
    }
    if (end == 0 or end > 16) return null;
    return std.fmt.parseFloat(f64, rest[0..end]) catch null;
}

pub const Job = struct {
    city_index: u32 = 0,
    cancelled: std.atomic.Value(bool) = std.atomic.Value(bool).init(false),
    ok: bool = false,
    reading: Reading = .{ .temp_c = 0, .wmo_code = 0 },
    body: [4096]u8 = undefined,

    pub fn prepare(self: *Job, city_index: u32) bool {
        if (city_index >= cities.len) return false;
        self.city_index = city_index;
        self.cancelled.store(false, .release);
        self.ok = false;
        self.reading = .{ .temp_c = 0, .wmo_code = 0 };
        return true;
    }

    pub fn cancel(user: ?*anyopaque, _: u64) callconv(.c) void {
        const self: *Job = @ptrCast(@alignCast(user orelse return));
        self.cancelled.store(true, .release);
        if (comptime builtin.os.tag == .windows and !builtin.is_test) shelf_weather_abort();
    }

    fn isCancelled(user: ?*anyopaque) callconv(.c) c_int {
        const self: *const Job = @ptrCast(@alignCast(user orelse return 1));
        return @intFromBool(self.cancelled.load(.acquire));
    }

    pub fn runSilent(user: ?*anyopaque) callconv(.c) void {
        const self: *Job = @ptrCast(@alignCast(user orelse return));
        if (self.cancelled.load(.acquire)) return;
        if (comptime builtin.os.tag != .windows or builtin.is_test) return;
        const city = cities[self.city_index];
        var path_buf: [256]u8 = undefined;
        const path = std.fmt.bufPrint(
            &path_buf,
            "/v1/forecast?latitude={s}&longitude={s}&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code&timezone=auto",
            .{ city.lat, city.lon },
        ) catch return;
        var out_len: usize = 0;
        const fetched = shelf_weather_fetch(path.ptr, path.len, &self.body, self.body.len, &out_len, &isCancelled, self);
        if (self.cancelled.load(.acquire)) return;
        if (fetched == 0 or out_len == 0 or out_len > self.body.len) return;
        const parsed = parseOpenMeteo(self.body[0..out_len]) orelse return;
        self.reading = parsed;
        self.ok = true;
    }

    pub fn work(user: ?*anyopaque, ctx: [*c]const raw.PulseTaskContext) callconv(.c) u32 {
        const self: *Job = @ptrCast(@alignCast(user orelse return raw.PULSE_TASK_FAILED));
        if (ctx == null) return raw.PULSE_TASK_FAILED;
        if (self.cancelled.load(.acquire) or (if (ctx[0].cancelled) |check| check(ctx[0].context) != 0 else false)) return raw.PULSE_TASK_CANCELLED;
        runSilent(user);
        return if (self.cancelled.load(.acquire)) raw.PULSE_TASK_CANCELLED else raw.PULSE_TASK_COMPLETED;
    }
};

extern fn shelf_weather_fetch([*]const u8, usize, [*]u8, usize, *usize, *const fn (?*anyopaque) callconv(.c) c_int, ?*anyopaque) c_int;
extern fn shelf_weather_abort() void;

test "Open-Meteo parser extracts temperature, humidity, feels-like and weather code safely" {
    const sample =
        \\{"latitude":39.9,"current_units":{"temperature_2m":"°C"},"current":{"time":"2026-12-01T14:00","interval":900,"temperature_2m":23.6,"relative_humidity_2m":58,"apparent_temperature":22.2,"weather_code":2}}
    ;
    const r = parseOpenMeteo(sample).?;
    try std.testing.expectEqual(@as(i32, 24), r.temp_c);
    try std.testing.expectEqual(@as(u32, 2), r.wmo_code);
    try std.testing.expectEqual(@as(?i32, 22), r.feels_c);
    try std.testing.expectEqual(@as(?u32, 58), r.humidity_pct);
    var buf: [96]u8 = undefined;
    try std.testing.expectEqualStrings("北京 ⛅ 24°C", formatBadge(0, r, &buf));
    try std.testing.expectEqualStrings("香港 ⛅ 24°C · 体感 22°C · 湿度 58%", formatDetail(17, r, &buf));
    try std.testing.expect(parseOpenMeteo("{\"current\":{\"temperature_2m\":250.0,\"weather_code\":0}}") == null);
    try std.testing.expect(parseOpenMeteo("not json") == null);
}
