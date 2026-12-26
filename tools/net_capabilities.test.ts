// NOT ORIGINAL - the commands a script another player started may not run (round NETSEC): every command whose name
// looks like a file, profile, settings, process, network, memory, debug or tool capability is either in
// src/engine/script/net_origin.cpp's denied table or reviewed here as harmless (a query, a print, the game's own data
// read for display). A new command with such a name fails this test until it is placed on one side.

import assert from "node:assert/strict";
import { readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";

const SRC = join(import.meta.dirname, "..", "src");
const RISKY =
    /Save|Load(?!ing)|Delete|Format|File|Card|Disk|Upload|Download|Profile|Quit|Exec|ResetPS2|ResetHD|ToIPL|Viewer|Debugger|^Mem|Dump|Config|Preference|Volume|Connect|Join|Host|Kick|Ban|Buddy|Stats|Chat|SendMessage|Broadcast|Cheat|Unlock|Career|ScreenShot|LevelEditor_|PhotoMode_|Demo_|NewFrontend_|Teleport|ScreenMode|Gamma|Network|Server|Lobby|Internet|Logon|LogIn|LogOff|Motd|SignOut|Dashboard|Heap|QB|Pre(File)?$|Assert|Metrics|Profiler|Wireframe/;

// Reviewed: reads and queries (no change outside the session), prints, and loads of the game's own data by name.
const REVIEWED_HARMLESS = new Set([
    "AllLoadPreFinished",
    "AlreadyGotMotd",
    "AnyBuddyMessagesLeft",
    "AutoKickIsOn",
    "BuddyListFull",
    "CanHostGame",
    "CardIsDamaged",
    "CardIsForeign",
    "CardIsFormatted",
    "CardIsInSlot",
    "Career100_Available",
    "Career_Has",
    // (round T3PARTICLES: the calling skater's own particles - drawn only; a texture loaded from the game's images by name)
    "CareerBloodParticlesOff",
    "CareerBloodParticlesOn",
    "CareerLevelIs",
    "CareerSparksOff",
    "CareerSparksOn",
    "CheckPS2SaveState",
    "ConnectedToPeer",
    "EnteredNetworkGame",
    "ForEachSkaterProfile",
    "FormatText",
    "FoundServers",
    "GetCareerLevelScore",
    "GetCareerSaveInfo",
    "GetConfigurableTricksFromType",
    "GetCurrentGeomStats",
    "GetCurrentSkaterProfileIndex",
    "CurrentSkaterProfileIs", // (round COMBINEDFE: a condition - the profile manager's current index compared)
    "GetCustomSkaterFilename",
    "GetGammaValues",
    "GetMaxTHPS4FilesAllowed",
    "GetMemCardSpaceRequired",
    "GetMemProfileSize",
    "GetMetrics",
    "GetMostRecentSave",
    "GetParkEdMemStats",
    "GetPreferenceChecksum",
    "GetPreferenceString",
    "GetSaveInfo",
    "GetSkaterProfileInfo",
    "GetSkaterProfileInfoByName",
    "GetValueFromVolume",
    "GetViewerObjectID",
    "GoalManager_LevelLoad",
    "InInternetMode",
    "InPreFile",
    "IsAlreadyMyBuddy",
    "IsCareerMode",
    "IsHost",
    "IsInternetGameHost",
    "IsJoiningInternetGame",
    "IsLoadPreFinished",
    "LastBroadcastedOmnigonWas",
    "LoadAnim",
    "LoadFont",
    "LoadParticleTexture",
    "LoadSFPTexture",
    "LoadSound",
    "LoadStreamFrameAmp",
    "LoadTexture",
    "LoadedCustomSkater",
    "LobbyCheckKeyboard",
    "MemHeapExists",
    "NeedToRetrieveTopStats",
    "NetworkAdaptorInstalled",
    "NetworkGamePending",
    "NumPlayersInLobby",
    "NumServersInLobby",
    "OnServer",
    "PortedCareer_Active",
    "PortedCareer_GetCash",
    "PortedCareer_GetFlag",
    "PortedCareer_GetLevelFlag", // (round T1BRING: a read of the career's per-level flag)
    "PortedCareer_GetLevelFlagBit", // (round T3CHEATS: a read of the career's level flag)
    "PortedCareer_JustGotGoal", // (round REACH-T3GOALS: reads - a goal won since the level loaded)
    "PortedCareer_JustGotFlag", // (round REACH-T3GOALS: reads - a career flag set since the level loaded)
    "PortedCareer_JustGotLevelFlag", // (round REACH-T3GOALS: reads - a level flag set since the level loaded)
    "PortedCareer_JustGotLevelFlagBit", // (round T3CEND: reads - the level flag of a bit set since the level loaded)
    "PortedCareer_NewRecord", // (round T3CEND2: reads - whether the run made a level record)
    "PortedCareer_GetInitials", // (round T3CEND2: reads the career's initials into the script's own params)
    "PortedCareer_ClearScoreGoals", // (round REACH-T3GOALS: the run's score goals off - nothing saved, nothing run)
    "PortedCareer_CareerStartLevel", // (round T3CHEATS: the level the next writes act on - the writes are denied)
    "PortedCareer_CareerLevelIs", // (round T3INTRO2: reads THPS3's career level - CareerLevelIs)
    "PortedCareer_GetGoalTotal", // (a read of the career's goal count: nothing changed)
    "PortedCareer_GoalsWonMoreThan", // (round T3CAS5: a read of the goals the career has won)
    "PortedCareer_CanReplayGoal",
    "PortedCareer_CanImportSave", // (round SAVEIMPORT: whether the source game's save is there)
    "PortedCareer_CasFiles", // (round T3LOAD: a read of the saved skater files)
    // (round T1STORY: reads of the story's state - its chapter and stage, a chapter's status, the active goal, its level)
    "PortedCareer_ChapterStatus",
    "PortedCareer_GetActiveGoalId",
    "PortedCareer_GetChapterAndStage",
    "PortedCareer_HasStory",
    "PortedCareer_StoryLevel",
    "PortedCareer_CasFileExists",
    "PortedCareer_DeckUnlocked", // (round T3LOAD3: reads of the skater's DeckFlags / THPS3's unlock globals)
    "PortedCareer_AllSkatersUnlocked",
    "PortedCareer_CanReplayGoals",
    "PortedCareer_GoalEverWon",
    "PortedCareer_GoalTierOpen", // (round PERSKATER: a read of whether a goal tier is open)
    "PortedCareer_ViewGoalsLists", // (round T4GOALS3: a read of whether VIEW GOALS lists a goal)
    "PortedCareer_HasSave",
    "PortedCareer_ShowMenu", // (round CAREERUI2: which career's look the front end draws - nothing saved)
    "PortedCareer_HudScript", // (reads the career's HUD script for a THUG2 one into the script's own params)
    "PortedCareer_PickReplayGoal", // (the last goal the goal manager retries: session state, nothing saved)
    "PortedCareer_RuleOn", // (a read of the active career's rule)
    "PortedCareer_StatFloor", // (reads a stat's floor into the script's own params)
    "PortedCareer_StatsToSet", // (a read of the points to set; clears the career's reminder once they're spent)
    "PortedCareer_RunStarted", // (round T3SHOP2: reseeds the random streams at a run start only while a career whose game did so runs - never in a net game; nothing written)
    "PortedCareer_StatNames", // (reads the stats screen's rows into the script's own params)
    "PortedCareer_AddMinigameTime", // (round T4MINI: THPS4's minigame / betting guy command - the goals' session state, as the GoalManager_ commands; nothing written)
    "PortedCareer_BetAccepted", // (round T4MINI: THPS4's minigame / betting guy command - the goals' session state, as the GoalManager_ commands; nothing written)
    "PortedCareer_BetIsActive", // (round T4MINI: THPS4's minigame / betting guy command - the goals' session state, as the GoalManager_ commands; nothing written)
    "PortedCareer_BetOffered", // (round T4MINI: THPS4's minigame / betting guy command - the goals' session state, as the GoalManager_ commands; nothing written)
    "PortedCareer_BetRefused", // (round T4MINI: THPS4's minigame / betting guy command - the goals' session state, as the GoalManager_ commands; nothing written)
    "PortedCareer_CheckMinigameRecord", // (round T4MINI: THPS4's minigame / betting guy command - the goals' session state, as the GoalManager_ commands; nothing written)
    "PortedCareer_DeactivateAllMinigames", // (round T4MINI: THPS4's minigame / betting guy command - the goals' session state, as the GoalManager_ commands; nothing written)
    "PortedCareer_EndBetAttempt", // (round T4MINI: THPS4's minigame / betting guy command - the goals' session state, as the GoalManager_ commands; nothing written)
    "PortedCareer_InitializeAllMinigames", // (round T4MINI: THPS4's minigame / betting guy command - the goals' session state, as the GoalManager_ commands; nothing written)
    "PortedCareer_MoveBettingGuyNow", // (round T4MINI: THPS4's minigame / betting guy command - the goals' session state, as the GoalManager_ commands; nothing written)
    "PortedCareer_StartBetAttempt", // (round T4MINI: THPS4's minigame / betting guy command - the goals' session state, as the GoalManager_ commands; nothing written)
    "PortedCareer_WinBet", // (round T4MINI: THPS4's minigame / betting guy command - the goals' session state, as the GoalManager_ commands; nothing written)
    "PreLoadStreamDone",
    "PrintSkaterStats",
    "PrintSkaterStats2",
    "ProfileEquals",
    "ProfileLoggedIn",
    "SaveFailedDueToInsufficientSpace",
    "ScriptGetScreenMode",
    "StartPreLoadedStream",
    "StatsInCareer", // (reads whether the career owns the stats)
    "StatsLoggedIn",
    "TryingToJoinGame",
    "UsingDefaultMasterServers",
    "WaitAllLoadPre",
    "WaitLoadPre",
]);

function sources(folder: string, out: string[] = []): string[] {
    for (const entry of readdirSync(folder, { withFileTypes: true })) {
        const path = join(folder, entry.name);
        if (entry.isDirectory()) sources(path, out);
        else if (entry.name.endsWith(".cpp")) out.push(path);
    }
    return out;
}

function commandNames(): Set<string> {
    const names = new Set<string>();
    for (const file of sources(SRC)) {
        for (const match of readFileSync(file, "utf8").matchAll(/\{\s*\.name = "([A-Za-z0-9_]+)",\s*\.function/g)) {
            names.add(match[1] ?? "");
        }
    }
    return names;
}

function deniedNames(): Set<string> {
    const text = readFileSync(join(SRC, "engine", "script", "net_origin.cpp"), "utf8");
    return new Set([...text.matchAll(/\{"([A-Za-z0-9_]+)", k[A-Z][a-z]+\}/g)].map((match) => match[1] ?? ""));
}

test("every risky-looking command is denied to network-started scripts or reviewed as harmless", () => {
    const denied = deniedNames();
    const unplaced = [...commandNames()].filter(
        (name) => RISKY.test(name) && !denied.has(name) && !REVIEWED_HARMLESS.has(name),
    );
    assert.deepEqual(unplaced.sort(), []);
});

test("the denied table names only real commands, once each, and none of them is also reviewed", () => {
    const names = commandNames();
    const text = readFileSync(join(SRC, "engine", "script", "net_origin.cpp"), "utf8");
    const listed = [...text.matchAll(/\{"([A-Za-z0-9_]+)", k[A-Z][a-z]+\}/g)].map((match) => match[1] ?? "");
    assert.deepEqual(
        listed.filter((name) => !names.has(name)),
        [],
    );
    assert.deepEqual(
        listed.filter((name, i) => listed.indexOf(name) !== i),
        [],
    );
    assert.deepEqual(
        listed.filter((name) => REVIEWED_HARMLESS.has(name)),
        [],
    );
    assert.deepEqual(
        [...REVIEWED_HARMLESS].filter((name) => !names.has(name)),
        [],
    );
});

test("the capabilities the brief names are all denied", () => {
    const denied = deniedNames();
    for (const name of [
        "SaveToMemoryCard",
        "DeleteMemCardFile",
        "FormatCard",
        "SaveParkToDisk",
        "UploadFile",
        "DownloadFile",
        "ScreenShot",
        "AddSkaterProfile",
        "SetSkaterProfileInfo",
        "QuitGame",
        "LaunchViewer",
        "SetPreferencesFromUI",
        "SetConfig",
        "SendChatMessage",
        "SendMessage",
        "LoadQB",
        "LevelEditor_Start",
        "PhotoMode_Start",
        "TryCheatString",
        "GetPreferencePassword",
    ]) {
        assert.ok(denied.has(name), name);
    }
});
