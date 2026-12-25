// NOT ORIGINAL - scripts run on behalf of another player, and the commands refused to them (net_origin.h).
#include "engine/script/net_origin.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

#include "base/core/checksums.h"
#include "base/core/no_destroy.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "platform/run_log.h"

namespace script::net_origin {

namespace {

using enum Capability;

// The data: every command a network-started script may not run, by what it could do. A command not listed is game
// state only (the session's world, its objects, sounds, effects, screen text) - what the original's network scripts
// do. tools/net_capabilities.test.ts holds every command whose name looks like one of these capabilities to being
// listed here or reviewed as harmless there, so a new command can't slip past.
constexpr auto kDenied = std::to_array<DeniedCommand>({
    // files, saves, memory cards, uploads / downloads, screenshots
    {"SaveToMemoryCard", kFiles},
    {"LoadFromMemoryCard", kFiles},
    {"DeleteMemCardFile", kFiles},
    {"FormatCard", kFiles},
    {"MemCardFileExists", kFiles},
    {"GetMemCardDirectoryListing", kFiles},
    {"GetMemCardSpaceAvailable", kFiles},
    {"GetMemCardDataForUpload", kFiles},
    {"ClearMemCardDataForUpload", kFiles},
    {"CreateTemporaryMemCardPools", kFiles},
    {"RemoveTemporaryMemCardPools", kFiles},
    {"SaveParkToDisk", kFiles},
    {"LoadParkFromDisk", kFiles},
    {"SetCustomSkaterFilename", kFiles},
    {"ScreenShot", kFiles},
    {"UploadFile", kFiles},
    {"DownloadFile", kFiles},
    {"DownloadDirectoryList", kFiles},
    {"DownloadMotd", kFiles},
    {"CancelFileTransfer", kFiles},
    {"FreeDirectoryListing", kFiles},
    {"FillVaultMenu", kFiles},
    {"LoadFaceTextureFromProfile", kFiles},
    {"SetFaceTextureFromVideoCapture", kFiles},
    // the player's skaters, profiles, records, unlocks, cheats
    {"AddSkaterProfile", kProfile},
    {"AddTemporaryProfile", kProfile},
    {"CreateProfile", kProfile},
    {"SetCurrentSkaterProfile", kProfile},
    {"SetSkaterProfileInfo", kProfile},
    {"SetSkaterProfileInfoByName", kProfile},
    {"SetSkaterProfileProperty", kProfile},
    {"ResetToDefaultProfile", kProfile},
    {"ResetAllToDefaultProfile", kProfile},
    {"ResetAllToDefaultStats", kProfile},
    {"SyncPlayer2Profile", kProfile},
    {"LockCurrentSkaterProfileIndex", kProfile},
    {"RememberTemporaryAppearance", kProfile},
    {"RestoreTemporaryAppearance", kProfile},
    {"SetInitialsString", kProfile},
    {"UpdateInitials", kProfile},
    {"UpdateRecords", kProfile},
    {"ResetComboRecords", kProfile},
    {"UpdateSkaterStats", kProfile},
    {"UnlockSkater", kProfile},
    {"TryCheatString", kProfile},
    {"CareerReset", kProfile},
    {"GoalManager_ResetCareer", kProfile},
    {"GoalManager_UnlockAllGoals", kProfile},
    {"GoalManager_UnlockGoal", kProfile},
    {"BindTrickToKeyCombo", kProfile},
    {"Career100_Apply", kProfile},
    // NOT ORIGINAL (round CAREER4) - the ported careers' progress and its file
    {"PortedCareer_Begin", kFiles},
    {"PortedCareer_End", kFiles},
    {"PortedCareer_Save", kFiles},
    {"PortedCareer_SetFlag", kFiles},
    {"PortedCareer_UnSetFlag", kFiles},
    {"PortedCareer_SetLevelFlag", kFiles}, // (round T1BRING: the career's per-level flags, saved with its file)
    {"PortedCareer_UnSetLevelFlag", kFiles},
    {"PortedCareer_SetGoalWon", kFiles}, // (round REACH-T3GOALS: THPS3's SetGoal - the goal won, saved)
    {"PortedCareer_SetScoreGoal", kFiles}, // (round REACH-T3GOALS: its score sets the goal won, saved, and spawns its script)
    {"PortedCareer_Reset", kFiles},
    {"PortedCareer_ImportSave", kFiles}, // (round SAVEIMPORT: reads the source game's save, writes the career's)
    {"PortedCareer_ResetLevelGoals", kFiles},
    {"PortedCareer_AddNodes", kMemory},
    {"PortedCareer_AddCash", kFiles}, // (round C4CASH)
    {"PortedCareer_SpendCash", kFiles}, // (round C4CASHLVL)
    {"PortedCareer_SetRule", kFiles}, // (round CAREERRULES: writes the career file)
    {"PortedCareer_CountWonGoal", kFiles}, // (round PROGOALS: the career's progress, saved with it)
    {"PortedCareer_OpenGoalTier", kFiles}, // (round PERSKATER: the career's goal tiers, saved with it)
    {"PortedCareer_MarkSkaterWon", kFiles},
    {"PortedCareer_AwardMinigameCash", kFiles}, // (round T4MINI: a minigame's cash, saved with the career)
    {"PortedCareer_RecordRun", kFiles}, // (round CAREERUI: the level's records, saved with the career)
    {"PortedCareer_UpdateRecords", kFiles}, // (round T3CEND2: THPS3's level records, saved with the career)
    {"PortedCareer_SetInitials", kFiles},    // (round T3CEND2: the career's initials, saved with it)
    {"PortedCareer_UpdateInitials", kFiles}, // (round T3CEND2: the new records' initials, saved)
    {"PortedCareer_LoadTexture", kMemory}, // (round GOALTRICKS 2: the career's screen pictures)
    {"PortedCareer_UnloadTexture", kMemory},
    {"PortedCareer_SaveCas", kFiles}, // (round T3LOAD: writes a saved skater file)
    {"PortedCareer_LoadCas", kFiles}, // (round T3LOAD: the skater chosen and its career, saved)
    {"PortedCareer_TryCheatString", kFiles}, // (round T3CHEATS: a code's script writes the career, saved)
    {"PortedCareer_SetGoalBit", kFiles},
    {"PortedCareer_UnSetGoal", kFiles}, // (round T3CHEATS2: a goal unbeaten - the career's save changed)
    {"PortedCareer_SetLevelFlagBit", kFiles},
    {"PortedCareer_ResetAppearance", kProfile}, // (round T3LOAD2: the skater's appearance changed)
    {"PortedCareer_RandomizeAppearance", kProfile},
    {"PortedCareer_ApplyAppearance", kProfile},
    {"PortedCareer_AdvanceStage", kFiles}, // (round T1STORY: the story's chapter and stage - the career's, saved)
    {"PortedCareer_SetChapterAndStage", kFiles},
    {"PortedCareer_SetGoalChaptersAndStages", kFiles},
    {"PortedCareer_RestartStage", kFiles},
    {"PortedCareer_RunLastStageScript", kFiles},
    {"PortedCareer_StoryTables", kFiles},
    {"PortedCareer_SetNeversoftSkater", kProfile}, // (round T3CHEATS3: the look, info and the skater's career)
    // NOT ORIGINAL (round FIX-TEXT, RT-A-07) - state changing commands the name search missed: the career and park
    // state the next save keeps, a forced level change, preferences and input. No script a peer may start (the 0x48 /
    // 0x49 allowlists: create_console_message, the levels' NetEnabled triggers and gap scripts) calls them; `Change`
    // stays allowed (create_console_message sets its line count with it).
    {"SetGlobalFlag", kProfile},
    {"UnSetGlobalFlag", kProfile},
    {"GiveAllGaps", kProfile},
    {"AwardStatPoint", kProfile},
    {"AwardSpecialTrickSlot", kProfile},
    {"SetStatOverride", kProfile},
    {"GoalManager_WinGoal", kProfile},
    {"GoalManager_TurnPro", kProfile},
    {"GoalManager_SetDifficultyLevel", kProfile},
    {"GoalManager_SpendGoalPoints", kProfile},
    {"GoalManager_UnBeatAllGoals", kProfile},
    {"GoalManager_ResetGoalFlags", kProfile},
    {"UpdateArcadeScores", kProfile},
    {"SetCustomParkName", kProfile},
    {"SetParkName", kProfile},
    {"ParkEditorSetGapName", kProfile},
    {"ChangeLevel", kProcess},
    {"LaunchLevel", kProcess},
    {"RequestLevel", kProcess},
    {"RestartLevel", kProcess},
    {"ResetLevel", kProcess},
    {"UnloadAllLevelGeometry", kProcess},
    {"VibrationOn", kSettings},
    {"VibrationOff", kSettings},
    {"SetMenuPadMappings", kSettings},
    {"UseUserSoundtrack", kSettings},
    {"UseStandardSoundtrack", kSettings},
    {"SetMusicMode", kSettings},
    {"AddMusicTrack", kSettings},
    {"ClearMusicTrackList", kSettings},
    {"DisableReset", kSettings},
    {"DisableKeyboard", kSettings},
    {"StopKeyboardHandler", kSettings},
    // preferences, configuration, volumes, screen modes
    {"SetPreferencesFromUI", kSettings},
    {"InitPrefsBeenox", kSettings},
    {"UseNetworkPreferences", kSettings},
    {"SetConfig", kSettings},
    {"SetMusicVolume", kSettings},
    {"SetSfxVolume", kSettings},
    {"SetMusicStreamVolume", kSettings},
    {"SetScreenMode", kSettings},
    {"ApplySplitScreenOptions", kSettings},
    // quitting, resets, other programs
    {"QuitGame", kProcess},
    {"LoadExecPS2", kProcess},
    {"ResetPS2", kProcess},
    {"ResetToIPL", kProcess},
    {"ResetHD", kProcess},
    {"ResetEngine", kProcess},
    {"LaunchViewer", kProcess},
    {"LaunchScriptDebugger", kProcess},
    {"ExitDemo", kProcess},
    // online: connections, joining, hosting, buddies, stats, messages to other players
    {"ConnectToInternet", kNetwork},
    {"DisconnectFromInternet", kNetwork},
    {"CancelConnectToInternet", kNetwork},
    {"LoadNetworkDrivers", kNetwork},
    {"GSEnableNet", kNetwork},
    {"GSDisableNet", kNetwork},
    {"SetNetworkMode", kNetwork},
    {"SetHostMode", kNetwork},
    {"SetServerMode", kNetwork},
    {"SetJoinMode", kNetwork},
    {"StartServer", kNetwork},
    {"StartNetworkLobby", kNetwork},
    {"JoinServer", kNetwork},
    {"ReattemptJoinServer", kNetwork},
    {"TryJoinServerIP", kNetwork},
    {"TryJoinInternetGame", kNetwork},
    {"JoinWithPassword", kNetwork},
    {"JoinBuddy", kNetwork},
    {"LeaveServer", kNetwork},
    {"ChooseServer", kNetwork},
    {"ChooseLobby", kNetwork},
    {"LobbyConnect", kNetwork},
    {"LobbyDisconnect", kNetwork},
    {"LeaveLobby", kNetwork},
    {"RejoinLobby", kNetwork},
    {"KickPlayer", kNetwork},
    {"BanPlayer", kNetwork},
    {"RemovePlayer", kNetwork},
    {"AddBuddy", kNetwork},
    {"RemoveBuddy", kNetwork},
    {"SendBuddyMessage", kNetwork},
    {"ProfileLogIn", kNetwork},
    {"ProfileLogOff", kNetwork},
    {"StatsLogIn", kNetwork},
    {"StatsLogOff", kNetwork},
    {"ReportStats", kNetwork},
    {"RetrievePersonalStats", kNetwork},
    {"RetrieveTopStats", kNetwork},
    {"SendChatMessage", kNetwork},
    {"SendMessage", kNetwork},
    {"SendException", kNetwork},
    {"SendFlag", kNetwork},
    {"SendGameOverToObservers", kNetwork},
    {"BroadcastObjectPlacements", kNetwork},
    {"BroadcastOmnigon", kNetwork},
    {"BroadcastProjectile", kNetwork},
    {"BroadcastEnterVehicle", kNetwork},
    {"EndNetworkGame", kNetwork},
    {"StartNetworkGame", kNetwork},
    {"NetLevelGate", kNetwork},
    // memory, the symbol table, script files
    {"MemInitHeap", kMemory},
    {"MemDeleteHeap", kMemory},
    {"MemPushContext", kMemory},
    {"MemPopContext", kMemory},
    {"SetMemThreadSafe", kMemory},
    {"PushMemProfile", kMemory},
    {"PopMemProfile", kMemory},
    {"SwitchToRegularPools", kMemory},
    {"AllocatePathManMemory", kMemory},
    {"InitSkaterHeaps", kMemory},
    {"FreeUpMemoryForPlayingPark", kMemory},
    {"CleanUpAndRemoveSymbol", kMemory},
    {"LoadQB", kMemory},
    {"UnloadQB", kMemory},
    {"LoadPreFile", kMemory},
    {"UnloadPreFile", kMemory},
    {"LoadPipPre", kMemory},
    {"UnLoadPipPre", kMemory},
    {"ScriptAssert", kMemory},
    // debug dumps, profilers, metrics, render debug modes
    {"Dump", kDebug},
    {"DumpHeaps", kDebug},
    {"DumpScripts", kDebug},
    {"DumpTextures", kDebug},
    {"DumpFragments", kDebug},
    {"DumpScreenElements", kDebug},
    {"DumpNetMessageStats", kDebug},
    {"DumpPipPreStatus", kDebug},
    {"PrintConfig", kDebug},
    {"EnableScriptPrintf", kDebug},
    {"ToggleMemMetrics", kDebug},
    {"ToggleNetMetrics", kDebug},
    {"MemViewToggle", kDebug},
    {"StartProfiler", kDebug},
    {"StopProfiler", kDebug},
    {"SetWireframeMode", kDebug},
    {"ToggleRigidBodyDebug", kDebug},
    // our own tools
    {"LevelEditor_Start", kTools},
    {"LevelEditor_Stop", kTools},
    {"LevelEditor_PickLevel", kTools},
    {"LevelEditor_PlayCamera", kTools},
    {"LevelEditor_EditorMode", kTools},
    {"PhotoMode_Start", kTools},
    {"PhotoMode_Item", kTools},
    {"Demo_Record", kTools},
    {"Demo_Play", kTools},
    {"Demo_Stop", kTools},
    {"Demo_Item", kTools},
    {"NewFrontend_Open", kTools},
    {"NewFrontend_Item", kTools},
    {"TeleportSkaterStanding", kTools},
    {"Demo_GetEntry", kTools},
    {"LevelEditor_Available", kTools},
    {"LevelEditor_EditedLevels", kTools},
    {"ThawBmx_LoadTexture", kTools},
    {"ParkEditorAreaSelectionDeletePieces", kTools},
    // more of the settings: the stored password, the controller and display preferences
    {"GetPreferencePassword", kSettings},
    {"ApplyChangeGamma", kSettings},
    {"AutoKickOn", kSettings},
    {"AutoKickOff", kSettings},
    {"SetScreenModeFromGameMode", kSettings},
    {"GotoXboxDashboard", kProcess},
    {"CareerStartLevel", kProfile},
    // more of the network: the server and lobby lists, sign-in, buddies, stats, teams
    {"FindServers", kNetwork},
    {"RefreshServerList", kNetwork},
    {"ForceServerListRefresh", kNetwork},
    {"StartServerList", kNetwork},
    {"StopServerList", kNetwork},
    {"FreeServerList", kNetwork},
    {"StartLobbyList", kNetwork},
    {"RetrieveServerInfo", kNetwork},
    {"DescribeServer", kNetwork},
    {"CancelJoinServer", kNetwork},
    {"TryJoinServerIPCancel", kNetwork},
    {"TryJoinServerIPSuccess", kNetwork},
    {"JoinServerComplete", kNetwork},
    {"CancelLobbyConnect", kNetwork},
    {"CancelLogon", kNetwork},
    {"SignOut", kNetwork},
    {"CancelMotdDownload", kNetwork},
    {"SetLobbyStatus", kNetwork},
    {"ResetConnectionTimer", kNetwork},
    {"LoadPendingPlayers", kNetwork},
    {"CancelAddBuddy", kNetwork},
    {"FillBuddyList", kNetwork},
    {"FillProspectiveBuddyList", kNetwork},
    {"FillLobbyProspectiveBuddyList", kNetwork},
    {"ShowNextBuddyMessage", kNetwork},
    {"FillStatsArrays", kNetwork},
    {"CleanUpTopStats", kNetwork},
    {"JoinTeam", kNetwork},
    // more of memory and loading: whole scenes, node arrays, collision, heaps, sound banks
    {"LoadScene", kMemory},
    {"LoadCollision", kMemory},
    {"LoadAsset", kMemory},
    {"LoadSkeleton", kMemory},
    {"LoadNodeArray", kMemory},
    {"ReLoadNodeArray", kMemory},
    {"NodeArrayManLoad", kMemory},
    {"LoadMusicHeader", kMemory},
    {"LoadStreamHeader", kMemory},
    {"LoadTerrainSounds", kMemory},
    {"AddSoundBanks", kMemory},
    {"ClearSoundBank", kMemory},
    {"RemoveAllSoundBanks", kMemory},
    {"ResizeCOIMHeap", kMemory},
    {"WaitForAsyncLoadToFinish", kMemory},
    // more of the debug tools
    {"AnalyzeHeap", kDebug},
    {"ToggleMetrics", kDebug},
    {"ProfileTasks", kDebug},
    {"ProfileTime", kDebug},
    {"SetViewerModel", kDebug},
    {"SetViewerAnim", kDebug},
    {"SetViewerLODDist", kDebug},
    {"ReloadViewerAnim", kDebug},
    {"ClearViewerObject", kDebug},
});

struct State {
    std::unordered_map<uint32_t, Capability> denied;            // by the command's checksum
    std::unordered_map<NativeFunction, uint32_t> function_names; // the C functions' names (built on first use)
    std::unordered_set<uint32_t> logged;
    uint32_t refusals = 0;
    int depth = 0;
};

State& state()
{
    static core::NoDestroy<State> s;
    State& st = s.get();
    if (st.denied.empty()) {
        for (const DeniedCommand& each : kDenied) {
            st.denied.emplace(checksums::hash_from_text(each.name), each.capability);
        }
    }
    return st;
}

const char* capability_text(Capability capability)
{
    switch (capability) {
    case kFiles:
        return "files";
    case kProfile:
        return "the player's profile";
    case kSettings:
        return "settings";
    case kProcess:
        return "the game's process";
    case kNetwork:
        return "online";
    case kMemory:
        return "memory";
    case kDebug:
        return "debug";
    case kTools:
        return "tools";
    }
    return "?";
}

} // namespace

std::span<const DeniedCommand> denied_commands() { return kDenied; }

bool active() { return state().depth > 0; }

Scope::Scope(bool on) : on_(on)
{
    if (on_) {
        ++state().depth;
    }
}

Scope::~Scope()
{
    if (on_) {
        --state().depth;
    }
}

bool denied_capability(uint32_t name, Capability* capability)
{
    const State& s = state();
    const auto found = s.denied.find(name);
    if (found == s.denied.end()) {
        return false;
    }
    if (capability) {
        *capability = found->second;
    }
    return true;
}

bool refuses(uint32_t name)
{
    if (!active()) {
        return false;
    }
    Capability capability{};
    if (!denied_capability(name, &capability)) {
        return false;
    }
    State& s = state();
    ++s.refusals;
    if (s.logged.size() < 256 && s.logged.insert(name).second) {
        get_log("net: a script another player started asked for %s (%s) - refused", find_checksum_name_or_unknown(name),
                capability_text(capability));
    }
    return true;
}

bool refuses(NativeFunction function)
{
    if (!active()) {
        return false;
    }
    State& s = state();
    auto found = s.function_names.find(function);
    if (found == s.function_names.end()) {
        // (built on first use, again when a function isn't there: one installed since)
        s.function_names.clear();
        for (SymbolTableEntry* symbol = get_next_symbol(nullptr); symbol; symbol = get_next_symbol(symbol)) {
            if (symbol->type() == QbValueKind::kNativeFunc) {
                s.function_names.emplace(symbol->value().function(), symbol->name_value());
            }
        }
        found = s.function_names.find(function);
    }
    if (found == s.function_names.end()) {
        // (a C function not among the symbols: not one a script names - refused, being unknown)
        ++s.refusals;
        return true;
    }
    return refuses(found->second);
}

uint32_t refusal_count() { return state().refusals; }

} // namespace script::net_origin
