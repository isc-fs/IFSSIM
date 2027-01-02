#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Widgets/SCompoundWidget.h"

class SVerticalBox;
class SScrollBox;
class STextBlock;
class FFSDSMissionControlClient;

DECLARE_DELEGATE_OneParam(FOnFSDSLaunchAgain, TSharedPtr<FJsonObject>);

/**
 * The menu's Jobs page, as the benchweb's: what waits and runs, then what finished with its
 * answer; a local job opens on its own page here (answer, runs, log), a benchweb runner's in the
 * browser. From Mission Control's backend:
 *
 *   GET  /api/bench/queue          the worker and the jobs (the benchweb's too), newest first
 *
 * One queue: on a PC that is also a benchweb runner, the team's jobs for it
 * come from the runner's agent (FFSDSRunnerLink, no sign-in) and are listed
 * among these, with who sent each and their own page.
 *   GET  /api/bench/job/{id}       a local job's answer and runs
 *   POST /api/bench/cancel/{id}, /api/bench/worker/stop, /api/bench/results/{id}/page
 *   POST /api/bench/benchweb/keep/{id}, /api/bench/benchweb/foxglove/{id} (links the sim opens)
 */
class SFSDSJobsPage : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SFSDSJobsPage) {}
		/** Whether the page is on screen: it polls the backend only then. */
		SLATE_ATTRIBUTE(bool, IsActive)
		SLATE_ARGUMENT(TSharedPtr<FFSDSMissionControlClient>, Client)
		SLATE_EVENT(FSimpleDelegate, OnNewRun)
		SLATE_EVENT(FOnFSDSLaunchAgain, OnLaunchAgain)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	/** Back to the list. */
	void ShowList();

private:
	struct FJob
	{
		FString Id, Name, State, Created, RequestedBy, Current, Progress, Waiting, Error, Answer, Level;
		TArray<bool> Squares;
		int32 Done = 0, Total = 0;
		bool bCancelRequested = false;
		FString Target, Runner, Url, KeepError;   // Target: local | runner; Url: the job in the benchweb
		bool bKeepUploading = false, bKeepRetries = false;
		FString Eta;              // a runner job's start and end, as the benchweb guesses them
		bool bTeam = false;       // a team job for this PC, as the runner's agent says it
		bool bOnlyTeam = false;   // ...and the backend doesn't list it: nothing to cancel or watch with from here
		FString Phase, Log, Dir;  // Phase: held | preparing | running
		bool IsLive() const { return State == TEXT("queued") || State == TEXT("running"); }
	};
	struct FRun { FString Scenario, Seed, Outcome, Folder, BestLap, Cones; bool bFinished = false; };
	TArray<FJob> Backend;    // what /api/bench/queue said last
	FString RunnerShown;     // the runner link's revision Jobs was made from

	EActiveTimerReturnType Poll(double Now, float Dt);
	void FetchQueue();
	/** Jobs: the backend's (Local) and the team's for this PC, newest first. */
	void Merge();
	void FetchTeamDetail();
	void FetchDetail();
	void Open(const FString& Id);
	void Rebuild();
	void RebuildList();
	void RebuildDetail();
	TSharedRef<SWidget> ListRow(const FJob& J, bool bLive, bool bEven);
	TSharedRef<SWidget> JobActions(const FJob& J);
	TSharedRef<SWidget> CancelButton(const FString& Id);
	const FJob* Find(const FString& Id) const;
	void Post(const FString& Path, const FString& What, const FString& Done, float Timeout = 30.f);
	void OpenResults(const FString& Id);
	/** Foxglove, in the browser or its desktop app, connected to a running benchweb job. */
	void OpenFoxglove(const FString& Id, bool bDesktop);
	/** <repo>/tools/sim_benchmark/results/.bench/queue/<id>, or empty. */
	static FString JobDir(const FString& Id);
	static FString ResultsDir();
	/** The end of the job's worker.log, read from disk. */
	static FString LogTail(const FString& Path);

	TAttribute<bool> IsActive;
	TSharedPtr<FFSDSMissionControlClient> Client;
	FSimpleDelegate OnNewRun;
	FOnFSDSLaunchAgain OnLaunchAgain;
	TSharedPtr<SVerticalBox> Body;

	bool bWasActive = false;
	double LastPolled = 0.0;    // hidden, its timer doesn't run: a gap means the page is back
	double Next = 0.0;
	int32 Filter = 0;   // 0 all, 1 waiting and running, 2 finished
	bool bKnown = false, bSignedIn = false;
	bool bWorkerAlive = false, bWorkerStopping = false;
	double WorkerStartingUntil = 0.0;
	TArray<FJob> Jobs;
	FString Shown;      // what the page was built from, so a poll that changes nothing keeps it
	FString Note;
	bool bNoteError = false;
	FString CancelArmedFor;
	double CancelArmedUntil = 0.0;

	FString OpenId;     // the job page shown; empty: the list
	bool bDetailKnown = false;
	FString DetailError, DetailCode, DetailAnswer, DetailLevel, LogShown;
	TSharedPtr<FJsonObject> DetailSpec;
	TArray<FRun> Runs;
	/** The job page's log: kept across rebuilds, so it stays where it was scrolled to. */
	TSharedPtr<SScrollBox> LogScroll;
	TSharedPtr<STextBlock> LogText;
	/** Stays at the log's end, until scrolled away from it. */
	bool bFollowLog = true;
};
