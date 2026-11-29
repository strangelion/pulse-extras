-- Opt-in SDK 3 read-only RPC. No script-controlled native pointers.
local version, present, total = sdk.call("sdk.probe.context_v1")
local selected, loading = sdk.call("context.summary")
if version and present > 0 and total >= present and selected and loading == 0 then
    if sdk.selection_count == 1 then
        return sdk.plan("copy.name")
    end
end
return sdk.plan()
