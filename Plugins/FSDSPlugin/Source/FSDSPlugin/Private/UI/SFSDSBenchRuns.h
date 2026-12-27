#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class SVerticalBox;
class FFSDSMissionControlClient;

/**
 * The benchmark runs on the menu's Results page: this PC's and the signed-in user's on the benchweb's
 * runners, newest first (GET /api/bench/queue), each finished one with "Open results". A runner's run
 * opens its page in the benchweb. A local run opens a page Mission Control writes into the job's folder
 * (POST /api/bench/results/{id}/page), a file that needs no internet.
 */
class SFSDSBenchRuns : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SFSDSBenchRuns) {}
		/** Whether the page is on screen: it polls the backend only then. */
		SLATE_ATTRIBUTE(bool, IsActive)
		SLATE_ARGUMENT(TSharedPtr<FFSDSMissionControlClient>, Client)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

private:
	struct FRun { FString Id, Name, State, Created, Target, Runner, Url; };

	EActiveTimerReturnType Poll(double Now, float Dt);
	void Fetch();
	void Rebuild();
	void Open(const FRun& Run);

	TAttribute<bool> IsActive;
	TSharedPtr<FFSDSMissionControlClient> Client;
	TSharedPtr<SVerticalBox> List;
	TArray<FRun> Runs;
	FString Shown;     // what the list was built from, so a poll that changes nothing keeps it
	FString Note;      // why the list is missing or short
	FString OpenNote;  // why the last "Open results" didn't
	FString Opening;   // the run whose page is being written
	bool bWasActive = false;
	bool bFetching = false;
	double Next = 0.0;
};
