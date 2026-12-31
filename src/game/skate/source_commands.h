#pragma once

// NOT ORIGINAL (round TWINTH29) - script commands of the source games (THPS3, THPS4) that THUG2 hasn't, with their
// meaning, for the ported levels' and careers' scripts. Before, the converters left every statement calling them out
// (core script_port "not in THUG2"). The converters keep them by name: thug2-level-converter-core thug2_cfuncs.ts
// ENGINE_CFUNC_NAMES. THUG2's own scripts call none of these names.
namespace source_commands {

// Registered with the other ported-career commands (ported_career::register_script_functions).
void register_script_functions();

// (THPS4's DebugFn 8123 / 8124: whether its bouncy objects made meanwhile get their suspension distance x 2.5 -
// THPS4.exe 0x00496E90 reads the flag 0x00AB752C. The engine doesn't size a bouncy object's suspension by its model as
// THPS4 does, so nothing reads it yet: the flag is kept, as THPS4 kept it.)
[[nodiscard]] bool bouncy_far_suspension();

} // namespace source_commands
