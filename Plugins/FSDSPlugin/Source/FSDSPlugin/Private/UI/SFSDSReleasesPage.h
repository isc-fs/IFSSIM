#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class SVerticalBox;

/**
 * The menu's Releases page: this sim, the newest build of the chosen channel and what changed
 * since this one, and every release with the zips it has. Checking, updating and going back are
 * FFSDSUpdater's; the list and the changes are GitHub's, asked when the page is opened (it
 * allows 60 calls an hour without a token).
 */
class SFSDSReleasesPage : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SFSDSReleasesPage) {}
		SLATE_ATTRIBUTE(bool, IsActive)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

private:
	struct FRelease
	{
		FString Tag, Date, Url, AssetCommit;
		bool bLinux = false, bWindows = false, bMac = false, bPre = false;
	};

	EActiveTimerReturnType Poll(double Now, float Dt);
	void FetchReleases();
	void FetchChanges();
	void Rebuild();
	/** The newest release of the chosen channel, or null. */
	const FRelease* Newest() const;
	/** The release picked in the list; the channel's newest until one is. */
	const FRelease* Picked() const;
	/** Whether this sim already is that release. */
	static bool IsThisSim(const FRelease& R);
	FString Chosen;   // its tag, empty for the newest

	TAttribute<bool> IsActive;
	TSharedPtr<SVerticalBox> Body;
	TArray<FRelease> Releases;
	FString ReleasesNote;
	TArray<FString> Changes;
	FString ChangesNote;
	FString ChangesFor;   // the tag they are up to
	double FetchedAt = 0.0;
	bool bAsking = false;
	int32 ShownChannel = -1;
};
