//! Optional `pulse.dialogs` V2 wrapper backed by the pinned v1.0.62 SDK.
//! Hosts older than 1.0.61 degrade gracefully to V1 dialogs.
const raw = @import("pulse_raw");

pub const name: []const u8 = raw.PULSE_DIALOGS_INTERFACE_NAME;
pub const version: u32 = raw.PULSE_DIALOGS_VERSION_2;

pub const StateChangedFn = raw.PulseDialogStateChanged;
pub const ClosedFn = raw.PulseDialogClosed;
pub const CommandFn = raw.PulseDialogCommandFn;
pub const Table = raw.PulseDialogsV2;

comptime {
    if (@sizeOf(usize) == 8) {
        if (@sizeOf(Table) != 72) @compileError("PulseDialogsV2 must be 72 bytes on x86_64");
        if (@offsetOf(Table, "subscribe_command") != 40) @compileError("PulseDialogsV2 subscribe_command offset");
        if (@offsetOf(Table, "unsubscribe_command") != 48) @compileError("PulseDialogsV2 unsubscribe_command offset");
        if (@offsetOf(Table, "update_model") != 56) @compileError("PulseDialogsV2 update_model offset");
        if (@offsetOf(Table, "get_state") != 64) @compileError("PulseDialogsV2 get_state offset");
    }
}
