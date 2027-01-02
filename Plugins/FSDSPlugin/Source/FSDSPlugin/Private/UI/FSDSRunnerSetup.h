#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "UI/FSDSStackStarter.h"

class FFSDSMissionControlClient;

/**
 * Runners, Add a runner, "Make this PC a runner": runs the benchweb's install
 * line for the signed-in user, so nobody copies it (and its secret) by hand, and the way
 * back. Windows only, as the line it asks for.
 */
class FFSDSRunnerSetup
{
public:
	static FFSDSRunnerSetup& Get();

	/** This user already has a runner registered on this PC. */
	static bool IsRunner();
	/** Its id on the benchweb; 0 when this PC isn't a runner. */
	static int32 ThisRunnerId();
	bool IsBusy() const { return bBusy; }
	/** What is happening, or how it ended; empty before anything did. */
	const FString& Text() const { return Note; }
	bool Failed() const { return bFailed; }

	void Install(const TSharedPtr<FFSDSMissionControlClient>& Client);
	void Remove(const TSharedPtr<FFSDSMissionControlClient>& Client);
	/** Who may send this PC jobs (only its owner unless the team is picked) and
	 *  which kinds it takes, chosen before registering; after, My runners changes them. */
	static constexpr int32 NumJobs = 3;
	bool ForTeam() const { return bTeam; }
	bool Takes(int32 Job) const { return bTakes[Job]; }
	void SetForTeam(bool bInTeam) { bTeam = bInTeam; }
	void SetTakes(int32 Job, bool bTake) { bTakes[Job] = bTake; }

private:
	bool Tick(float);
	void Run(const FString& Command);
	void Done(const FString& Text, bool bError);
	void Apply(const TSharedPtr<FFSDSMissionControlClient>& Client);

	FFSDSStackStarter Process;
	FString Note;
	TSharedPtr<FFSDSMissionControlClient> ApplyWith;
	bool bTeam = false;
	bool bTakes[NumJobs] = { true, false, false };
	bool bBusy = false, bFailed = false, bRemoving = false, bOpenedGitHub = false;
};
