-- Runtime SDK 2. Evaluated only on an explicit action invocation.
if sdk.selection_count == 1 then
    return sdk.plan("copy.name")
end
return sdk.plan()
