#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Widgets/SCompoundWidget.h"

class FFSDSMissionControlClient;
class SEditableTextBox;
class SFSDSBenchPage;
class SVerticalBox;

/**
 * The benchweb's smaller pages in the menu: Presets, Season, Compare and Who can do what.
 * All of it is the benchweb's, reached through the backend.
 */
class SFSDSWebPage : public SCompoundWidget
{
public:
	enum class EKind : uint8 { Presets, Season, Compare, Access };

	SLATE_BEGIN_ARGS(SFSDSWebPage) : _Kind(EKind::Presets) {}
		SLATE_ARGUMENT(EKind, Kind)
		SLATE_ATTRIBUTE(bool, IsActive)
		SLATE_ARGUMENT(TSharedPtr<FFSDSMissionControlClient>, Client)
		/** Presets: the cart they are saved from and added to. */
		SLATE_ARGUMENT(TSharedPtr<SFSDSBenchPage>, Bench)
		SLATE_EVENT(FSimpleDelegate, OnLaunchPage)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

private:
	EActiveTimerReturnType Poll(double Now, float Dt);
	void Fetch();
	void Rebuild();
	void Send(const FString& Path, const TSharedRef<FJsonObject>& Body);
	void Presets();
	void Season();
	void Compare();
	void Access();
	void Line(const FString& Text, bool bMuted = false);
	/** Whether this is the second click on the same thing. */
	bool Sure(const FString& What);
	void AddPreset(const TSharedPtr<FJsonObject>& Preset);
	void SaveCart();

	EKind Kind = EKind::Presets;
	TSharedPtr<FFSDSMissionControlClient> Client;
	TSharedPtr<SFSDSBenchPage> Bench;
	TAttribute<bool> IsActive;
	FSimpleDelegate OnLaunchPage;
	TSharedPtr<SVerticalBox> Body;
	/** Kept across redraws, so what was typed stays. */
	TSharedPtr<SEditableTextBox> Input;
	TSharedPtr<FJsonObject> Data;
	FString Note, Said, Asked, Jobs, Seen;
	double FetchedAt = 0.0;
};
