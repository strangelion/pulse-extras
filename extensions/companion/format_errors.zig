//! Pure Chinese formatting and error-translation helpers for Companion Manager.
//! Extracted from `extensions/companion/main.zig` to keep pure text/error logic
//! independently testable and decoupled from host UI/lifecycle state.
const std = @import("std");
const library = @import("companion_library");

pub fn recoveryText(report: library.RecoveryReport, buffer: []u8) ![]const u8 {
    return std.fmt.bufPrint(buffer, "最近一次只读扫描：已登记 {d} · 缺失 {d} · 孤立目录 {d} · 待处理目录 {d} · 待处理记录 {d} · 孤立偏好 {d} · 无效项 {d} · 未知项 {d} · 未预留 ID {d} · 隔离待恢复 {d} · 未登记保留 {d}。隔离逻辑字节：待恢复 {d} B · 未登记 {d} B · 未统计目录 {d}。凭证 {d} · 待处理凭证 {d} · 清理标记 {d} · 待处理清理 {d} · 诊断历史待处理 {d}。未验证文件内容，未执行清理。", .{ report.registered, report.missing, report.orphan_packages, report.pending_directories, report.pending_records, report.orphan_preferences, report.invalid, report.unknown, report.unreserved, report.quarantined_registered, report.quarantined_removed, report.quarantine_registered_bytes, report.quarantine_removed_bytes, report.quarantine_unmeasured, report.receipts, report.receipt_pending, report.cleanup_markers, report.cleanup_pending, report.history_pending });
}

pub fn recoverySuffix(snapshot: *const library.RecoverySnapshot, id: u64) []const u8 {
    return switch (snapshot.stateFor(id) orelse return "") {
        .normal => " · 扫描：目录在位",
        .interrupted_removal => " · 扫描：隔离待恢复",
        .missing => " · 扫描：目录缺失",
        .blocked => " · 扫描：需检查",
    };
}

pub fn quarantineText(detail: library.QuarantineDetail, buffer: []u8) ![]const u8 {
    const state: []const u8 = switch (detail.state) {
        .interrupted_removal => "登记未移除，待恢复",
        .unregistered_retained => "未登记保留（来源未证实）",
        .blocked => "异常，需人工检查",
    };
    const evidence: []const u8 = switch (detail.receipt_state) {
        .absent => "",
        .matched_identity => " · 凭证身份匹配",
        .invalid => " · 凭证异常",
        .unavailable => " · 凭证未验证",
        .cleanup_started => " · 清理事务未确认，禁止重试",
    };
    if (detail.logical_bytes) |bytes| return std.fmt.bufPrint(buffer, "#{d} · {s}{s} · {d} B", .{ detail.id, state, evidence, bytes });
    return std.fmt.bufPrint(buffer, "#{d} · {s}{s} · 大小未统计", .{ detail.id, state, evidence });
}

pub fn profileText(profile: library.Profile, buffer: []u8) []const u8 {
    return std.fmt.bufPrint(buffer, "{d}% · 置顶{s} · 低动态{s}", .{ profile.scale, if (profile.topmost) "开" else "关", if (profile.reduced) "开" else "关" }) catch unreachable;
}

// Actionable Chinese text for worker/runtime failures that reach a status line.
// Unknown reasons keep the bare error name so diagnostics stay unchanged.
pub fn workFailureText(err: anyerror) []const u8 {
    return switch (err) {
        error.PackageStageAccessDenied => "无法写入桌宠私有目录：安全软件可能拦截了未签名的导入助手，请放行后重试",
        error.MarketSearchTimeout => "市场目录扫描超过180秒；已停止，重试可复用已验证缓存",
        error.NetworkTimeout => "网络请求超时；请检查网络或代理后重试",
        error.CorruptPayload => "素材压缩包或图像数据已损坏，无法解码；请重新下载或导出后重试",
        error.InvalidArchive, error.UnsupportedArchive => "压缩包或图像文件无效；支持 OpenPets / Shimeji ZIP、GIF 或 PNG",
        error.UnsupportedFormat => "未识别的桌宠格式；请提供 OpenPets、Shimeji (shime*.png)、GIF 或 PNG 素材",
        error.InvalidFormat => "桌宠素材结构无效（缺少必需的图像帧或 pet.json 配置）",
        error.ResourceLimit => "素材尺寸、帧数或体积超过安全上限（单图 ≤16 MiB / 总计 ≤64 MiB / 帧数 ≤64）",
        error.UnsafePath, error.DuplicatePath => "压缩包内包含不安全或重复的路径，已拒绝导入",
        error.InvalidSource => "路径或来源 ID 无效；可留空自动识别，手动 ID 仅支持小写字母、数字、短横线和下划线",
        error.InvalidMetadata => "原生素材 pet.json 缺少有效 ID 或元数据无效",
        error.SourceIdMismatch => "手动来源 ID 与 pet.json 不一致；请留空自动识别",
        error.OutOfMemory => "导入内存不足；请减少素材大小或关闭其他应用后重试",
        error.ActiveInstances => "存在运行中的桌宠实例；请先停止全部桌宠再操作",
        error.UnknownAsset => "素材不存在或已被移除；请刷新列表",
        error.UnverifiedAsset, error.NeedsRevalidation => "素材校验摘要不完整或已过期，需要重新验证",
        error.StaleSelection => "素材状态已变化；请刷新后重试",
        error.RecoveryRequired => "检测到未完成的导入或移除状态，请先在「恢复与隔离」中扫描检查",
        error.PrivateRootBusy => "私有素材目录正被其他任务占用；请稍后重试",
        error.Capacity, error.BudgetExceeded => "已达到实例数量或内存预算上限",
        error.ReadinessTimeout => "桌宠启动超时未渲染首帧；请检查素材或重试",
        error.ChildExited => "桌宠进程异常退出；可点击启动按钮重新启动",
        error.UnconfirmedShutdown => "桌宠进程未在超时内确认退出，已中止会话",
        error.PickerFailed, error.InvalidPickerOutput => "系统文件选择器未返回有效路径，请手动填写",
        error.BrowserOpenFailed, error.BrowserUnavailable => "无法打开系统默认浏览器，请手动访问官网",
        else => @errorName(err),
    };
}

test "workFailureText distinguishes format, corruption, limit, and source ID errors" {
    try std.testing.expect(std.mem.indexOf(u8, workFailureText(error.UnsupportedFormat), "Shimeji") != null);
    try std.testing.expect(std.mem.indexOf(u8, workFailureText(error.InvalidFormat), "结构无效") != null);
    try std.testing.expect(std.mem.indexOf(u8, workFailureText(error.CorruptPayload), "已损坏") != null);
    try std.testing.expect(std.mem.indexOf(u8, workFailureText(error.ResourceLimit), "64") != null);
    try std.testing.expect(std.mem.indexOf(u8, workFailureText(error.SourceIdMismatch), "pet.json") != null);
    try std.testing.expectEqualStrings("UnexpectedCustomError", workFailureText(error.UnexpectedCustomError));
}
