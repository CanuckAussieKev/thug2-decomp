#pragma once

namespace ext {
class Extension;
}

// NOT ORIGINAL (round C4CASHLVL) - the debug cash hotkey, for trying the THPS4 career's cash purchases (Carnival and
// Chicago, bought with cash in the career's level list) without playing for the money.
//
// thug2-decomp.ini [debug] cash_hotkey=1 (default 0, off) turns it on; [Keybinds] CashHotkey= the key (an SDL scan code
// number or a key's name, "F5" by default); [debug] cash_hotkey_amount= what each press adds (default 1000). While a
// ported career with cash (THPS4's) is the active one - in its level, its pause menu, its level list - each press adds the
// amount to the career's cash (saved, the HUD's cash redrawn) and shows "DEBUG: +$1000 - CASH $n". Careers otherwise
// have no tool keys (sys/tool_gate.h): with the switch off the key isn't read at all.
namespace ported_career::cash_key {

ext::Extension& extension();

} // namespace ported_career::cash_key
