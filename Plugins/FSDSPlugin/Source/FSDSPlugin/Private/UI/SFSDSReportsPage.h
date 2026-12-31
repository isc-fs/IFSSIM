#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Widgets/SCompoundWidget.h"

class FFSDSMissionControlClient;
class SVerticalBox;

/**
 * The menu's Reports page, as the benchweb's: the benchmark reports there are and the latest jobs
 * that made each. The charts are the web's, so a job opens there.
 */
class SFSDSReportsPage : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SFSDSReportsPage) {}
		SLATE_ATTRIBUTE(bool, IsActive)
		SLATE_ARGUMENT(TSharedPtr<FFSDSMissionControlClient>, Client)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

private:
	EActiveTimerReturnType Poll(double Now, float Dt);
	void Fetch();
	void Rebuild();

	TSharedPtr<FFSDSMissionControlClient> Client;
	TAttribute<bool> IsActive;
	TSharedPtr<SVerticalBox> Body;
	TArray<TSharedPtr<FJsonObject>> Reports;
	FString Url, Note = TEXT("Reading the reports...");
	double FetchedAt = 0.0;
};
