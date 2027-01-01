#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Widgets/SCompoundWidget.h"

class SVerticalBox;
class SWrapBox;
class SHorizontalBox;
class FFSDSMissionControlClient;
class SFSDSParamsBox;
struct FFSDSMcReply;

/**
 * The menu's Launch page, as the benchweb's: a shop. Each card adds a test to the cart; the
 * pipeline and the runner are the whole cart's; Launch queues them one by one and starts the
 * local worker. Through Mission Control's backend (bench_queue.py):
 *
 *   GET  /api/bench/presets      what a launch starts from (bench.yaml's checks) and override files
 *   GET  /api/bench/manifest     what a spec can set: benchmarks and their settings, bags, missions, tracks
 *   POST /api/bench/check        the worker's validation: the spec's problems, or its jobs
 *   POST /api/bench/name         the job's name, by the benchweb's rule
 *   POST /api/bench/launch       queue it: Local, or a benchweb runner (its id, with the working copy's snapshot)
 *   GET  /api/bench/queue      whether a worker is up (the jobs are SFSDSJobsPage's)
 *   GET  /api/bench/rig          this machine's checks, for the component boxes
 *
 * The cards and bundles are the benchweb's (bench_queue.py). The open test's own settings are
 * shown under them; everything else bench.yaml declares is under More settings (drawn from the
 * manifest, so a new setting appears without touching the sim). The spec fields it sets, and its words for them, are
 * registered in SFSDSBenchPageFields.inl; tools/sim_benchmark/tests/test_schema.py checks
 * that list against run_spec.py --print-schema (the benchweb's form) both ways.
 * Each test in the cart is a copy of its card's spec (the draft), so what the form doesn't show
 * (notes, a sweep) rides along.
 */
DECLARE_DELEGATE_OneParam(FOnFSDSQueued, const FString& /*job id*/);

class SFSDSBenchPage : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SFSDSBenchPage) {}
		/** Whether the page is on screen: it polls the backend only then. */
		SLATE_ATTRIBUTE(bool, IsActive)
		SLATE_ARGUMENT(TSharedPtr<FFSDSMissionControlClient>, Client)
		/** The Drive card. */
		SLATE_EVENT(FSimpleDelegate, OnDrivePage)
		/** The whole cart is queued. */
		SLATE_EVENT(FSimpleDelegate, OnLaunched)
		/** Each job as it is queued. */
		SLATE_EVENT(FOnFSDSQueued, OnQueued)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	/** The cart and the whole cart's versions are kept for the menu's next opening. */
	virtual ~SFSDSBenchPage() override;

	/** Puts a job's spec in the cart again (the job page's Launch again). */
	void AddSpec(const TSharedPtr<FJsonObject>& Spec, const FString& Title);
	/** The cart's tests as specs, to save as a preset. */
	TArray<TSharedPtr<FJsonObject>> CartSpecs();
	/** Starts the local queue's worker on the host; false, with why, if it couldn't. */
	static bool LaunchWorker(FString& Error);
	/** The benchweb, for the menu's top bar. */
	const FString& BenchwebLogin() const { return BwLogin; }
	const FString& BenchwebUrl() const { return BwUrl; }
	void OpenSignIn();
	/** Starts GitHub's sign-in from wherever the button is; while one waits,
	 *  opens GitHub again. */
	void SignInNow();
	/** The code to type on GitHub; empty when no sign-in waits. */
	FString SignInCode() const { return bBwSigning ? BwUserCode : FString(); }
	const FString& SignInError() const { return BwError; }
	/** A sign-in asked for before the backend was up: it goes on by itself. */
	bool IsSignInWaiting() const { return SignInWaitUntil > 0.0; }
	void SignOut();
	/** Keeps the sign-in current while another page shows: Slate runs no timer of a page that isn't drawn. */
	void PollSignInShown();

	/** What a component box shows. */
	enum class EBox : uint8 { Ready, NotNow, Never, Unknown };

private:
	// --- what the backend offers ---------------------------------------------
	struct FPreset
	{
		FString Name, Title, About, Error;   // Name: the check's id ("own-3": saved on the benchweb)
		TSharedPtr<FJsonObject> Spec;
		TArray<FString> Needs;
		bool bOwn = false, bMine = false;
	};
	struct FOverride { FString Name, About, Error; TSharedPtr<FJsonObject> Pipeline; };
	struct FSetting { FString Name, Type, Help; TArray<FString> Choices; };
	struct FBench
	{
		FString Name, Title, Description, Bags;
		TArray<FString> Parts;
		TArray<FSetting> Settings;
	};
	/** A card: a test it adds to the cart. */
	struct FCard { FString Title, Sub, Group, Check; TSharedPtr<FJsonObject> Spec; };
	struct FBundleItem { FString Title, Check; TSharedPtr<FJsonObject> Spec; };
	/** A bundle or a saved preset: several tests at once. */
	struct FBundle { FString Title, Sub; TArray<FBundleItem> Items; bool bOwn = false; };
	/** A test in the cart: its own draft of the spec, as the form left it. */
	struct FCartItem
	{
		FString Title, Check, DraftName, AutoName, Error;
		TSharedPtr<FJsonObject> Base, Draft;
		TArray<FString> Overrides;
		bool bOwn = false, bNameTouched = false, bEdited = false;
		/** Its check while another item is open: of which spec, and what it said. */
		FString CheckedKey;
		bool bCheckDone = false, bCheckOk = false;
		/** How long it takes on the runner, of which spec; below zero: not known. */
		FString EstimateKey, Starts;
		double Seconds = -1.0;
		bool bAtLeast = false;
		TArray<FString> Needs, Errors;
	};
	struct FPart { FString Status, Reason; };
	/** A benchweb runner: what the Target choice and, when picked, the component boxes read. */
	struct FRunner
	{
		int32 Id = 0;
		FString Name, Reason;
		bool bOnline = false, bMayLaunch = true, bKnown = false, bStale = true;
		double AgeS = 0.0;
		TMap<FString, FPart> Parts;
	};

	EActiveTimerReturnType Poll(double Now, float Dt);
	void FetchPresets();
	void FetchManifest();
	// --- the benchweb ---------------------------------------------------------
	void FetchBenchweb();
	void FetchRunners();
	/** The presets saved on the benchweb, once signed in. */
	void FetchOwnPresets();
	void StartSignIn();
	void PollSignIn();
	void RebuildTarget();
	void PickTarget(int32 RunnerId);
	const FRunner* CurrentRunner() const;
	/** The working copy goes to a hidden ref (on the host), then the job is queued with it. */
	void LaunchOnRunner();
	/** Whether the spec leaves a repository's code to this working copy. */
	bool UsesWorkingCopy() const;
	void FetchRig();
	void Check();
	/** The job's name (the benchweb's rule) and, on a runner, how long it would take. */
	void FetchName();
	void FetchEstimate();
	void FetchCartEstimates();
	/** "Save cart as preset": the first click asks for a name, the second saves. */
	void SavePreset();
	TSharedPtr<class SEditableTextBox> PresetName;
	bool bNamingPreset = false;
	double NextEstimates = 0.0;
	/** A test that reads bags starts with the newest one. */
	void FillBags();
	void Launch();

	// --- the draft spec ------------------------------------------------------
	/** The draft's benchmarks.<Bench>, made when bCreate. */
	TSharedPtr<FJsonObject> BenchObj(const FString& Bench, bool bCreate = false) const;
	TSharedPtr<FJsonObject> SettingsObj(const FString& Bench, bool bCreate = false) const;
	bool HasBench(const FString& Bench) const { return BenchObj(Bench).IsValid(); }
	/** Whether the draft runs any benchmark. */
	bool HasBenchmarks() const;
	/** A list-valued choice stored as "a,b" (settings.missions, .tracks) or "all". */
	TArray<FString> CsvSetting(const FString& Bench, const FString& Setting) const;
	void SetCsvSetting(const FString& Bench, const FString& Setting, const TArray<FString>& Values);
	/** The draft changed: check it again shortly. */
	void Edited();
	/** What is queued: the draft, its name and the chosen override files merged in. */
	TSharedRef<FJsonObject> BuildSpec() const;
	TSharedRef<FJsonObject> BuildSpec(const TSharedPtr<FJsonObject>& From, const TArray<FString>& Picked, const FString& Name) const;
	FString SpecName() const;
	/** settings.pipeline_on of the benchmarks that have it: bench_pc unless set. */
	FString PipelineOn() const;
	void SetPipelineOn(const FString& Where);
	bool CanPickPipeline() const;

	// --- the cart --------------------------------------------------------------
	void AddToCart(const FString& Title, const FString& Check, const TSharedPtr<FJsonObject>& Spec, bool bOwn);
	void ShowItem(int32 Index);
	void RemoveItem(int32 Index);
	void SaveOpen();
	void RebuildCart();
	void RebuildCards();
	/** Whether a spec runs a benchmark that reads bags, and there are none of its kind. */
	bool LacksBags(const TSharedPtr<FJsonObject>& Spec) const;
	void PostNext(const FString& SnapshotId);
	/** Only the worker's state: the jobs are the Jobs page's. */
	void FetchQueue();
	FText MachineText() const;
	FText SumText() const;
	FText DetailText() const;
	bool HasNotReady() const;

	// --- drawing -------------------------------------------------------------
	void RebuildForm();
	/** The Setup tab: the components and this machine. */
	void RebuildSetup();
	/** The choices that matter for a benchmark; and, under More settings, its others. */
	void AddBenchRows(const FBench& B);
	void AddMoreRows(const FBench& B);
	TSharedRef<SWidget> MakeSettingRow(const FBench& B, const FSetting& S);
	TSharedRef<SWidget> MakeMissionsRow(const FBench& B);
	TSharedRef<SWidget> MakeTracksRow(const FBench& B);
	TSharedRef<SWidget> MakeBagsRow(const FBench& B);
	TSharedRef<SWidget> MakePartsRow(const FBench& B);
	TSharedRef<SWidget> MakePipelineChoice();
	/** The components a run uses: Sim, Pipeline (and where it runs), boards; each with the
	 *  version a run would use and whether this machine can run it now. */
	TSharedRef<SWidget> MakeComponents();
	TSharedRef<SWidget> MakeComponent(const FText& Title, TFunction<FString()> Part, TFunction<FString()> Version,
		TSharedPtr<SWidget> Extra, const FText& Note, float Width = 270.f);
	/** The boards box's choices: none, real (HIL) or emulated (vHIL), the system, each board's firmware. */
	TSharedRef<SWidget> MakeBoardsChoices();
	/** The version picker under the boxes: a repository's PRs and branches, or a typed ref. */
	TSharedRef<SWidget> MakePicker();
	/** Current: what is chosen now ("branch", "#88", "branch@commit"), to start from. */
	void OpenPicker(const FString& Title, const FString& Repo, const FString& Current, TFunction<void(const FString&)> OnPick);
	void FetchRefs(const FString& Repo);
	/** The latest commits of the picker's branch or PR, for its commit field. */
	void FetchCommits();
	/** The draft's code.<Repo> (a branch, #PR or commit); empty: this checkout. */
	FString CodeRef(const FString& Repo) const;
	void SetCodeRef(const FString& Repo, const FString& Ref);
	/** The draft's boards: (mode: hil or vhil, system, firmware), null when none. */
	TSharedPtr<FJsonObject> BoardsObj(bool bCreate = false) const;
	FString BoardsMode() const;
	void SetBoardsMode(const FString& Mode);
	TArray<FString> BoardsInRun() const;
	/** run_spec.py --rig on the host: checks this machine (and its code) for the boxes. */
	void CheckMachine();
	TSharedRef<SWidget> MakeOverridesRow();
	/** A count: settings.<Setting>, or the spec's repeats when Setting is empty. */
	TSharedRef<SWidget> MakeCountRow(const FBench& B, const FString& Setting, const FString& Label, const FString& Help);


	const FPreset* Chosen() const;
	/** A box's state and why, for the chosen target. */
	EBox BoxState(const FString& Part, FString* Why = nullptr) const;
	/** What the draft needs that this machine never has; empty if nothing. */
	FString NeverHere() const;
	/** Checks the cart's other items, each again whenever its spec changes. */
	void CheckOthers();
	const TArray<FString>& Needs() const;
	bool CanQueue() const;
	static FString RepoDir();
	void SetNote(const FString& Text, bool bError) { Note = Text; bNoteError = bError; }
	FString Unreachable(const FString& What, const FFSDSMcReply& R) const;

	TAttribute<bool> IsActive;
	TSharedPtr<FFSDSMissionControlClient> Client;
	bool bWasActive = false;
	double LastPolled = 0.0;    // hidden, its timer doesn't run: a gap means the page is back
	double NextQueue = 0.0, NextRig = 0.0;

	TArray<FCard> Cards;
	TArray<FBundle> Bundles, Own;   // Own: saved on the benchweb
	TArray<FCartItem> Cart;
	static TArray<FCartItem> KeptCart;
	int32 OpenItem = INDEX_NONE;    // the one whose settings show; its draft is in Draft
	FPreset Current;                // what the open item was made from
	TSharedPtr<FJsonObject> PlanningSpec;   // the planning-control check, for job names
	TMap<FString, FString> CartCode;        // code.<repo> for every test in the cart
	int32 Launched = 0;
	FSimpleDelegate OnDrivePage, OnLaunched;
	FOnFSDSQueued OnQueued;
	TArray<FOverride> Overrides;
	FString PresetsNote;
	TSharedPtr<SVerticalBox> CardBox, CartBox;

	bool bManifestKnown = false;
	FString ManifestError;
	TArray<FBench> Benches;
	TMap<FString, TArray<FString>> BagsByKind;
	TArray<FString> Missions, TrackNames;
	TMap<FString, TArray<FString>> MissionTracks;   // each mission's own tracks (missions.yaml)
	FString PipelineRepo;   // owner/name on GitHub
	FString IfssimRepo;     // the same, for code.ifssim on a runner target
	struct FFirmware { FString Repo, Default; };
	TMap<FString, FFirmware> Firmware;   // per board (bench.yaml boards.firmware)
	TArray<FString> HilBoards;
	TArray<TPair<FString, TArray<FString>>> VhilSystems;   // id, its boards

	// the version picker
	struct FPull { int32 Number = 0; FString Title, Branch; };
	FString PickerTitle, PickerRepo, PickerError;
	FString PickerBranch, PickerCommit;   // what the two fields hold
	struct FCommit { FString Sha, Date, Message; };
	TArray<FCommit> PickerCommits;
	FString CommitsFor, CommitsError;   // the branch PickerCommits are of
	bool bCommitsLoading = false;
	TFunction<void(const FString&)> PickerSet;
	TArray<FString> PickerBranches;
	TArray<FPull> PickerPulls;
	FString PickerDefault;
	bool bPickerLoading = false;
	TMap<FString, FString> SetupText;   // the Setup tab's typed fields

	TSharedPtr<FJsonObject> Draft;
	FString DraftName;          // what the name box says, once typed in
	bool bNameTouched = false;
	bool bEdited = false;       // the draft differs from the preset
	TArray<FString> ChosenOverrides;
	TMap<FString, FString> FieldText;   // what each number/text field shows, as typed
	bool bMoreOpen = false;
	FString AutoName;           // the benchweb's name for the draft
	FString Estimate;           // "about 12 min", on a runner with past runs
	bool bTracksOpen = false, bOverridesOpen = false;
	TSharedPtr<SVerticalBox> FormBox;
	TSharedPtr<SFSDSParamsBox> ParamsBox;   // the open test's pipeline parameters
	TSharedPtr<SVerticalBox> SetupBox;
	int32 Tab = 0;   // 0 Run, 1 Setup

	double CheckDueAt = 0.0;    // 0: nothing to check
	int32 CheckSerial = 0;
	bool bChecked = false, bCheckOk = false;
	int32 CheckJobs = 0;
	int32 CheckRuns = 0;
	TArray<FString> CheckErrors, CheckLabels, CheckNeeds, CheckLines;

	bool bRunner = false;       // a benchweb runner is the target (RunnerId)
	int32 RunnerId = 0;
	bool bLaunching = false;

	// the benchweb: sign-in, runners
	bool bBwKnown = false, bBwSignedIn = false, bBwSigning = false, bBwOpen = false;
	double SignInWaitUntil = 0.0, SignInRetryAt = 0.0;
	FString BwUrl, BwLogin, BwError, BwUserCode, BwUri;
	static constexpr const TCHAR* TeamBenchweb = TEXT("https://benchweb.iscracingteam.com");
	FString BwUrlText = TeamBenchweb;
	TArray<FRunner> Runners;
	bool bRunnersKnown = false;
	FString RunnersError;
	TSharedPtr<SVerticalBox> TargetBox;
	TSharedPtr<SVerticalBox> BwBox;
	double NextBw = 0.0, NextRunners = 0.0, NextSignInPoll = 0.0;
	/** Next retry of the cards and tests the backend didn't give. */
	double NextCards = 0.0;
	bool bKeepLocal = false;    // signed in, keep the next local run's results on this PC
	bool bSnapshotting = false;
	FString SnapshotId;

	bool bRigKnown = false, bRigStale = true;
	FString RigReason, RigId;
	TMap<FString, FPart> Parts;
	struct FCode { FString Commit, Branch; bool bDirty = false; };
	TMap<FString, FCode> Code;   // the code a local run uses (rig.json's code)
	double RigAge = 0.0;
	double NextMachineCheck = 0.0, MachineCheckUntil = 0.0;

	bool bQueueKnown = false;
	bool bWorkerAlive = false;

	FString Note;
	bool bNoteError = false;
};
