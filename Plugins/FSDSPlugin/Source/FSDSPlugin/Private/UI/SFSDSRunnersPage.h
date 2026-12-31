#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Widgets/SCompoundWidget.h"

class FFSDSMissionControlClient;
class SVerticalBox;
struct FFSDSMcReply;

/**
 * The menu's Runners page, as the benchweb's: every runner, your own to pause, rename, limit or
 * remove, and how to add one. All of it is the benchweb's, reached through the backend.
 */
class SFSDSRunnersPage : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SFSDSRunnersPage) {}
		SLATE_ATTRIBUTE(bool, IsActive)
		SLATE_ARGUMENT(TSharedPtr<FFSDSMissionControlClient>, Client)
		/** This PC's own setup is in Settings. */
		SLATE_EVENT(FSimpleDelegate, OnThisPc)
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

	TSharedPtr<FFSDSMissionControlClient> Client;
	TAttribute<bool> IsActive;
	FSimpleDelegate OnThisPc;
	TSharedPtr<SVerticalBox> Body;
	TArray<TSharedPtr<FJsonObject>> Runners;
	FString Note, Seen;
	int32 Me = 0, View = 0, Removing = 0;
	double FetchedAt = 0.0;
};
