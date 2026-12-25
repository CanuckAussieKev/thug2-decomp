#pragma once

// NOT ORIGINAL - every word the new front end shows the player (ours; see new_frontend.h), in one table so the copy is
// reviewed in one place: screen titles, item labels, helper lines (the line at the foot of a list - empty: none), kickers,
// tags, hints, the options' names / help / choices, notes. The voice is a skate game's menus: short, plain, no
// parentheses, no explanations of how things work, no file names or ini keys (those only behind [frontend]
// show_ini_keys=1). The original game's own words that ours repeats (the difficulty lines, the career warning) are
// THUG2's text as it ships. Log lines, automation replies and ids are not here (nobody playing sees them).
namespace frontend::new_frontend::text_tools {

// --- headers (the mono line at the top of the column) and screen titles ------------------------------------------
inline constexpr const char* kTitleMain = "THUG2";
inline constexpr const char* kTitleCareer = "Career";
inline constexpr const char* kTitleStory = "THUG2 story";
inline constexpr const char* kTitleClassic = "Classic mode";
inline constexpr const char* kTitleCreate = "Create";
inline constexpr const char* kTitleOptions = "Options";
inline constexpr const char* kTitleFreeSkate = "Free skate";
inline constexpr const char* kTitleChangeLevel = "Change level";
inline constexpr const char* kTitleEditLevel = "Level editor";
inline constexpr const char* kTitleNetLevel = "Net game level";
inline constexpr const char* kLevelsTab = "Levels"; // (the game's own level select's one tab outside a career)
inline constexpr const char* kTitlePaused = "Paused";
inline constexpr const char* kTitleMenu = "Menu"; // (a restyled list without a title)
inline constexpr const char* kItemWithoutWords = "Select"; // (an item with no words and nothing to name it by)
// Edit Tricks' table: its columns' headings (the lip tricks' list has no double tap).
inline constexpr const char* kColumnCombo = "Combo";
inline constexpr const char* kColumnTaps = "Tap / Double tap";
inline constexpr const char* kColumnTrick = "Trick";
inline constexpr const char* kTitleSkaters = "Select skater";
inline constexpr const char* kTitleKeyboard = "Enter text"; // (the on-screen keyboard without a title)
inline constexpr const char* kTitleStats = "Stats"; // (the stats screen without a title of its own)
inline constexpr const char* kTitleGoals = "Goals"; // (a goals screen whose level has no name)
inline constexpr const char* kBack = "Back";                // (the header's back arrow)

// --- the main menu: label, helper line, the art's kicker -----------------------------------------------------------
inline constexpr const char* kCareer = "Career";
inline constexpr const char* kCareerHelp = "";
inline constexpr const char* kFreeSkate = "Free Skate";
inline constexpr const char* kFreeSkateHelp = "No goals. No clock. Just skate.";
inline constexpr const char* kOnline = "Online";
inline constexpr const char* kOnlineHelp = "";
inline constexpr const char* kCreate = "Create";
inline constexpr const char* kCreateHelp = "";
inline constexpr const char* kOptions = "Options";
inline constexpr const char* kOptionsHelp = "";
inline constexpr const char* kQuit = "Quit";
inline constexpr const char* kQuitHelp = "";
// The kicker over the highlighted item's big name: "Main menu — 02".
inline constexpr const char* kMainKicker = "Main menu";
// The last level played, on the hints row: "X Resume Airport".
inline constexpr const char* kHintResume = "X Resume";

// --- the career ---------------------------------------------------------------------------------------------------
// (the career menu's divider between THUG2's own modes and the ported careers)
inline constexpr const char* kExtras = "Extras";
inline constexpr const char* kStoryThug2 = "THUG2 Story";
inline constexpr const char* kStoryThug2Help = "The World Destruction Tour.";
inline constexpr const char* kClassic = "Classic";
inline constexpr const char* kClassicHelp = "Two-minute runs. Old-school goals.";
inline constexpr const char* kStoryThug = "THUG Story";
inline constexpr const char* kStoryThugHelp = "";
inline constexpr const char* kComingSoon = "Coming soon"; // (the tag after a disabled item)
inline constexpr const char* kContinue = "Continue";
inline constexpr const char* kContinueHelp = "";
inline constexpr const char* kNewStory = "New story";
inline constexpr const char* kNewClassic = "New classic";
inline constexpr const char* kNewHelp = "";
inline constexpr const char* kLoad = "Load game";
inline constexpr const char* kLoadHelp = "";
// The difficulties: THUG2's own lines (its difficulty menu's helper text).
inline constexpr const char* kNormal = "Normal";
// Before a new career / a load over a started one: THUG2's own warning ("Any unsaved changes to your current story
// mode will be lost." - the part in the middle is the mode).

// --- create -------------------------------------------------------------------------------------------------------
inline constexpr const char* kCas = "Create-A-Skater";
inline constexpr const char* kCat = "Create-A-Trick";
inline constexpr const char* kCag = "Create-A-Goal";
inline constexpr const char* kCap = "Create-A-Park";
inline constexpr const char* kCagr = "Create-A-Graphic";
inline constexpr const char* kLevelEditor = "Level Editor";
inline constexpr const char* kCreateItemHelp = "";
// (round CAREERSHOP) a bought item in a shop's list (the source's own mark - ItemRead::owned_)
inline constexpr const char* kOwned = "Owned";

// --- online -------------------------------------------------------------------------------------------------------
inline constexpr const char* kLobbies = "Lobbies";

// --- the pause menu -----------------------------------------------------------------------------------------------
inline constexpr const char* kResume = "Resume";
inline constexpr const char* kRetryGoal = "Retry";
inline constexpr const char* kRetryLastGoal = "Retry last";
inline constexpr const char* kRestart = "Restart";
inline constexpr const char* kChangeLevel = "Change level";
inline constexpr const char* kPauseLevelEditor = "Level editor";
inline constexpr const char* kPauseOptions = "Options";
inline constexpr const char* kPauseMenu = "Pause menu";
inline constexpr const char* kQuitToMenu = "Quit to menu";
inline constexpr const char* kViewGoals = "Goals";
inline constexpr const char* kYourOptions = "Your options";
// (round GAMEUI: the game's own pause items, said shorter)
inline constexpr const char* kEndRun = "End run";
inline constexpr const char* kEndGoal = "End goal";
inline constexpr const char* kStartRun = "Start run";
inline constexpr const char* kChangeSkater = "Change skater";
// The session row: "Best combo 20,005", "Gaps 3/14", "Time 01:52".
inline constexpr const char* kLabelBestChain = "Best combo";
inline constexpr const char* kGaps = "Gaps";
inline constexpr const char* kGoals = "Goals";
inline constexpr const char* kTime = "Time";

// --- hints ----------------------------------------------------------------------------------------------------------
inline constexpr const char* kHintSelect = "A Select";
inline constexpr const char* kHintOpen = "A Open";
inline constexpr const char* kHintAccept = "A Accept";
inline constexpr const char* kHintBack = "B Back";
inline constexpr const char* kHintResumeLevel = "B Resume";
inline constexpr const char* kHintChange = "Left Right Change";
// The arrow buttons in the game's own words (its helper lines' arrow glyphs).
inline constexpr const char* kKeyUp = "Up";
inline constexpr const char* kKeyDown = "Down";
inline constexpr const char* kKeyLeft = "Left";
inline constexpr const char* kKeyRight = "Right";
inline constexpr const char* kKeyUpLeft = "Up-Left";
inline constexpr const char* kKeyUpRight = "Up-Right";
inline constexpr const char* kKeyDownLeft = "Down-Left";
inline constexpr const char* kKeyDownRight = "Down-Right";
// The pad's buttons as the hints name them (pad_button_label_for: every button in the game's texts).
inline constexpr const char* kPadA = "A";
inline constexpr const char* kPadB = "B";
inline constexpr const char* kPadX = "X";
inline constexpr const char* kPadY = "Y";
inline constexpr const char* kPadLB = "LB";
inline constexpr const char* kPadRB = "RB";
inline constexpr const char* kPadLT = "LT";
inline constexpr const char* kPadRT = "RT";
inline constexpr const char* kPadBothTriggers = "LT+RT";
inline constexpr const char* kPadStart = "Start";
inline constexpr const char* kPadSelect = "Select";
inline constexpr const char* kHintGroup = "LB RB Group";
inline constexpr const char* kHintSkater = "Left Right Skater";
inline constexpr const char* kHintLoadSkater = "E Load skater";
// (the stats screen)
inline constexpr const char* kHintStat = "Up Down Stat";
inline constexpr const char* kHintColumn = "Left Right Column";
inline constexpr const char* kHintEditStat = "A Change";
inline constexpr const char* kHintDone = "B Done";
inline constexpr const char* kPointsLeft = "Points left";
inline constexpr const char* kPleaseWait = "Hang tight";
// (the goals screen: its kicker, the count's word, each goal's state, its reward - "+500")
inline constexpr const char* kGoalsKicker = "Goals";
inline constexpr const char* kGoalsEndRun = "Run over";
inline constexpr const char* kGoalsDone = "done";
inline constexpr const char* kGoalsNone = "No goals here.";
inline constexpr const char* kGoalWon = "Done";
inline constexpr const char* kGoalWonThisRun = "New";
inline constexpr const char* kGoalLocked = "Locked";
inline constexpr const char* kGoalUnseen = "Not found";
// (round CAREERRESET: a goal of a ported career won and rewarded before, its level's goals reset - played again, its
// rewards not given again; shown in place of its reward)
inline constexpr const char* kGoalReplay = "Replay";
// (a career's GAME PROGRESS - the goals screen's look: its kicker, its points rows)
inline constexpr const char* kProgressKicker = "Game progress";
inline constexpr const char* kProgressPoints = "Career points";
inline constexpr const char* kProgressCash = "Cash";
inline constexpr const char* kProgressStatPoints = "Stat points to spend";
inline constexpr const char* kProgressNone = "No career data.";
inline constexpr const char* kHintContinue = "A Continue";
// (round T3CEND2: a ported career's end-of-run statistics and level records - THPS3's screens' headings)
inline constexpr const char* kRecordsStatistics = "Statistics";
inline constexpr const char* kRecordsLevel = "Level records";
inline constexpr const char* kRecordsHighScores = "High scores";
inline constexpr const char* kRecordsBestCombos = "Best combos";
inline constexpr const char* kRecordsBestCombo = "Best combo";
inline constexpr const char* kRecordsNew = "New";
// (a competition's screens - round C3COMP: heat results, final results)
inline constexpr const char* kCompetitionKicker = "Competition";
inline constexpr const char* kCompetitionHeat = "Heat";     // "Heat 2 of 3"
inline constexpr const char* kCompetitionOf = "of";
inline constexpr const char* kCompetitionFinal = "Final results";
inline constexpr const char* kCompetitionJudges = "Judges";
inline constexpr const char* kCompetitionScore = "Run score";
inline constexpr const char* kCompetitionStandings = "Standings";
inline constexpr const char* kCompetitionAfterOne = "After 1 heat";
inline constexpr const char* kCompetitionAfterTwo = "Best 2 heats";
inline constexpr const char* kCompetitionPlace = "place";    // "3rd place"
inline constexpr const char* kCompetitionGold = "Gold medal";
inline constexpr const char* kCompetitionSilver = "Silver medal";
inline constexpr const char* kCompetitionBronze = "Bronze medal";
inline constexpr const char* kCompetitionNoMedal = "No medal. Maybe next time.";
inline constexpr const char* kCompetitionYou = "You";
inline constexpr const char* kHintPlayGoal = "A Play";
inline constexpr const char* kHintGoalList = "Left Right List";
// (a ported career's level list - round CAREERLAYOUT: its kicker, the figures on its right, the cash group's heading,
// the lock's cost words - "8 pro pts" -, the hints of a closed level that can be had)
inline constexpr const char* kCareerKicker = "Levels";
inline constexpr const char* kCareerActionsKicker = "Options"; // (round CAREERUI2: the lane of its game's career menu rows)
inline constexpr const char* kCareerProPts = "Pro pts";
inline constexpr const char* kCareerCash = "Cash";
inline constexpr const char* kCareerStatPts = "Stat pts";
inline constexpr const char* kCareerCashGroup = "Unlock with cash";
inline constexpr const char* kCareerCostPoints = "pro pts";
// (round CAREERUI) a ported career's notes (the right column of its level list and GAME PROGRESS): the labels ours, the
// words the source games' own where they had them (THPS3's level screen, THPS4's level select and game progress)
inline constexpr const char* kNotePlayingAs = "Playing as";
inline constexpr const char* kNoteLocked = "Locked";
inline constexpr const char* kNoteGoals = "Goals";
inline constexpr const char* kNoteMedal = "Medal";
inline constexpr const char* kNoteStatPoints = "Stat points";
inline constexpr const char* kNoteDeck = "Deck";
inline constexpr const char* kNoteCashIcons = "Cash icons";
inline constexpr const char* kNoteGaps = "Gaps";
inline constexpr const char* kNoteRecords = "Records";
inline constexpr const char* kNoteHighScore = "High score";
inline constexpr const char* kNoteBestCombo = "Best combo";
inline constexpr const char* kNoteLongestCombo = "Longest combo";
inline constexpr const char* kNoteLongestGrind = "Longest grind";
inline constexpr const char* kNoteLongestManual = "Longest manual";
inline constexpr const char* kNoteLongestLip = "Longest lip trick";
inline constexpr const char* kNoteSecs = "secs";
inline constexpr const char* kNoteYes = "Yes";
inline constexpr const char* kNoteNo = "No";
inline constexpr const char* kNoteGold = "Gold";
inline constexpr const char* kNoteSilver = "Silver";
inline constexpr const char* kNoteBronze = "Bronze";
inline constexpr const char* kNoteNone = "None";
inline constexpr const char* kNoteCareer = "Career";
inline constexpr const char* kNoteProChallenge = "Pro challenge";
inline constexpr const char* kNoteProChallengeOf = "'s Pro Challenge";
inline constexpr const char* kNoteProPointsToUnlock = "more Pro Points to unlock";
inline constexpr const char* kNoteStatus = "Status";
inline constexpr const char* kNotePro = "Pro";
inline constexpr const char* kNoteAmateur = "Amateur";
inline constexpr const char* kNoteOpen = "Open";
inline constexpr const char* kNoteTotalGoals = "Total goals";
inline constexpr const char* kNoteTotalCash = "Total cash";
inline constexpr const char* kNoteComplete = "Complete";
inline constexpr const char* kNoteNotFinished = "Not Finished";
inline constexpr const char* kNoteMedals = "Medals";
inline constexpr const char* kNoteBuyInShop = "Buy this level in the secrets shop.";
inline constexpr const char* kNoteProPointsNext = "Pro Points to unlock the next level";
inline constexpr const char* kNoteOf = "of";
inline constexpr const char* kProgressProChallenges = "Pro challenges";
inline constexpr const char* kShopKicker = "Shop";
inline constexpr const char* kDifficultyTitle = "Difficulty"; // (round T1STORY: a story career's new-story menu)
inline constexpr const char* kDifficultyKicker = "New Story";
inline constexpr const char* kChapterKicker = "Chapter"; // (round T1STORY: a story career's chapter menu)
inline constexpr const char* kChapterToContinue = "Goals to go on";
inline constexpr const char* kChapterStage = "Stage";
inline constexpr const char* kChapterStatusDone = "Done";
inline constexpr const char* kChapterStatusOpen = "Open";
inline constexpr const char* kChapterStatusLocked = "Locked";
inline constexpr const char* kNotePrice = "Price";
inline constexpr const char* kNoteRecord = "Record";
inline constexpr const char* kHintUnlock = "A Unlock";
inline constexpr const char* kHintBuy = "A Buy";

// --- the level select ---------------------------------------------------------------------------------------------
inline constexpr const char* kSkate = "Skate";
inline constexpr const char* kEdit = "Edit";
inline constexpr const char* kSelect = "Select"; // (a network game's level: chosen, not skated yet)
inline constexpr const char* kLocked = "Locked";
inline constexpr const char* kNoLevels = "No levels here.";

// --- options ------------------------------------------------------------------------------------------------------
inline constexpr const char* kGameOptions = "Game options";
inline constexpr const char* kGameOptionsValue = "Sound, controls";
inline constexpr const char* kGameOptionsHelp = "Sound, controls, display and more.";
inline constexpr const char* kOpen = "Open";
inline constexpr const char* kRestartToApply = "Restart to apply";
// (round CS: a setting read as a level loads - the level loads again once you're back in it)
inline constexpr const char* kReloadsLevel = "Reloads the level";
inline constexpr const char* kCouldntSave = "Couldn't save settings.";
inline constexpr const char* kOff = "Off";
inline constexpr const char* kOn = "On";
// (each setting's name, help line and choices, and why one is greyed: the settings model's words -
// engine/config/settings_text.h)

// --- restyled original screens --------------------------------------------------------------------------------------
inline constexpr const char* kDialogConfirm = "Hold up";
inline constexpr const char* kDialogNotice = "Heads up";
inline constexpr const char* kSkater = "Skater";

// --- graphics setup (the Options screen's Graphics tab: guided steps and the advanced list) -------------------------
inline constexpr const char* kGuidedSetup = "Guided setup";
inline constexpr const char* kGuidedSetupHelp = "A few questions, then the picture is set.";
inline constexpr const char* kGuidedStart = "Start";
inline constexpr const char* kGuidedTitle = "Graphics setup";
inline constexpr const char* kGuidedStepLook = "Step 1 - The look";
inline constexpr const char* kGuidedStepQuality = "Step 2 - Quality";
inline constexpr const char* kGuidedStepUpscaling = "Step 3 - Upscaling";
inline constexpr const char* kGuidedNameLook = "Pick a look";
inline constexpr const char* kGuidedNameQuality = "Pick a level";
inline constexpr const char* kGuidedNameUpscaling = "Pick a boost";
inline constexpr const char* kGuidedRecommended = "Recommended";
inline constexpr const char* kGuidedLookClassicLine = "The game as it was. No ray tracing, no new effects.";
inline constexpr const char* kGuidedLookEnhancedLine = "The new renderer. Next you pick how far to push it.";
inline constexpr const char* kGuidedLevelLow = "Sun, sky and lamp light. Easy on the GPU.";
inline constexpr const char* kGuidedLevelMedium = "Adds shadows, occlusion, clouds, grass and building detail.";
inline constexpr const char* kGuidedLevelHigh = "Adds bounce light, reflections, fog and finer detail.";
inline constexpr const char* kGuidedLevelUltra = "Everything on, as far as it goes.";
// A group's head on the Graphics tab: what the group covers, then what its level means.
inline constexpr const char* kGroupLighting = "Lamps, bounce light and ambient occlusion.";
inline constexpr const char* kGroupShadows = "Shadows from the sun, the lamps and the objects.";
inline constexpr const char* kGroupReflections = "Water and mirror reflections.";
inline constexpr const char* kGroupSky = "Sun, sky, clouds and fog.";
inline constexpr const char* kGroupSurfaces = "Materials, relief and surface detail.";
inline constexpr const char* kGroupScenery = "Grass, clutter, decals and view distance.";
inline constexpr const char* kGroupImage = "Colour, exposure, bloom and texture filtering.";
inline constexpr const char* kGroupWeather = "Time of day, snow and rain. Classic: the level's own.";
inline constexpr const char* kGroupStyle = "A look laid over the picture. Classic: none.";
inline constexpr const char* kGroupUpscaling = "Render smaller, draw bigger. Classic: off.";
inline constexpr const char* kGroupPerformance = "Renderer, frame rate, frame generation and window.";
inline constexpr const char* kLevelLineOff = "As the original game drew it.";
inline constexpr const char* kLevelLineCustom = "Your own mix. Pick a level to set it all at once.";
inline constexpr const char* kGuidedUpscaleOff = "Native size. Sharpest, slowest.";
inline constexpr const char* kGuidedUpscaleNative = "Native size with the upscaler's smoothing.";
inline constexpr const char* kGuidedUpscaleQuality = "Near native sharpness, more frames.";
inline constexpr const char* kGuidedUpscaleBalanced = "A good balance.";
inline constexpr const char* kGuidedUpscalePerformance = "Most frames, a softer picture.";
inline constexpr const char* kGuidedUpscaleNameOff = "Off";
inline constexpr const char* kGuidedUpscaleNameNative = "Native";
inline constexpr const char* kGuidedUpscaleNameQuality = "Quality";
inline constexpr const char* kGuidedUpscaleNameBalanced = "Balanced";
inline constexpr const char* kGuidedUpscaleNamePerformance = "Performance";
inline constexpr const char* kHintPick = "A Pick";
inline constexpr const char* kHintOpenGroup = "A Open";
inline constexpr const char* kHintCloseGroup = "A Close";
inline constexpr const char* kHintLevel = "Left Right Level";
inline constexpr const char* kGuidedDone = "Graphics set. Fine-tune it below.";

} // namespace frontend::new_frontend::text_tools
