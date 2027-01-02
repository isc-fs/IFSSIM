#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Widgets/SCompoundWidget.h"

class FFSDSMissionControlClient;
class SVerticalBox;
struct FFSDSMcReply;

/**
 * The menu's Runners page, as the benchweb's: every runner, your own to pause, rename, limit or
 * remove, and how to add one. The one place for this PC's runner too: Add a runner registers it
 * (FFSDSRunnerSetup), My runners changes it. The list is the benchweb's, reached through the backend.
 */
class SFSDSRunnersPage : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SFSDSRunnersPage) {}
		SLATE_ATTRIBUTE(bool, IsActive)
		SLATE_ARGUMENT(TSharedPtr<FFSDSMissionControlClient>, Client)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

private:
	EActiveTimerReturnType Poll(double Now, float Dt);
	void Fetch();
	void Rebuild();
	void Change(int32 Id, const TSharedRef<FJsonObject>& Body, const TCHAR* Suffix = TEXT(""));
	void Remove(int32 Id);
	void Done(const FFSDSMcReply& Reply);
	TSharedRef<SWidget> Card(const TSharedPtr<FJsonObject>& Runner);
	/** Add a runner's own part: making this PC one. */
	void BuildThisPc();
	/** Whether the benchweb's list has this PC's runner. */
	bool ListsThisPc() const;

	TSharedPtr<FFSDSMissionControlClient> Client;
	TAttribute<bool> IsActive;
	TSharedPtr<SVerticalBox> Body;
	TArray<TSharedPtr<FJsonObject>> Runners;
	FString Note, Seen;
	int32 Me = 0, View = 0, Removing = 0, ThisPc = 0;
	/** The last list came from the benchweb: signed in. */
	bool bListed = false;
	double FetchedAt = 0.0;
};
