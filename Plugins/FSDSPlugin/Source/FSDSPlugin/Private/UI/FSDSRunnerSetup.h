#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "UI/FSDSStackStarter.h"

class FFSDSMissionControlClient;

/**
 * Settings, "Make this PC a runner": runs the benchweb's install line for the
 * signed-in user, so nobody copies it (and its secret) by hand, and the way
 * back. Windows only, as the line it asks for.
 */
class FFSDSRunnerSetup
{
public:
	static FFSDSRunnerSetup& Get();

	/** This user already has a runner registered on this PC. */
	static bool IsRunner();
	bool IsBusy() const { return bBusy; }
	/** What is happening, or how it ended; empty before anything did. */
	const FString& Text() const { return Note; }
	bool Failed() const { return bFailed; }

	void Install(const TSharedPtr<FFSDSMissionControlClient>& Client);
	void Remove(const TSharedPtr<FFSDSMissionControlClient>& Client);
	/** Who may send this PC jobs: only its owner unless the whole team is picked,
	 *  before registering or after. */
	bool ForTeam() const { return bTeam; }
	void SetForTeam(const TSharedPtr<FFSDSMissionControlClient>& Client, bool bInTeam);
	/** Reads the choice this PC's runner has on the benchweb. */
	void Refresh(const TSharedPtr<FFSDSMissionControlClient>& Client);

private:
	bool Tick(float);
	void Run(const FString& Command);
	void Done(const FString& Text, bool bError);

	FFSDSStackStarter Process;
	FString Note;
	TSharedPtr<FFSDSMissionControlClient> ApplyWith;
	bool bTeam = false;
	bool bBusy = false, bFailed = false, bRemoving = false, bOpenedGitHub = false;
};
