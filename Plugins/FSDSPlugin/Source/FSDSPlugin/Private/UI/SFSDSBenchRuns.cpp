#include "UI/SFSDSBenchRuns.h"

#include "UI/FSDSMissionControlClient.h"
#include "UI/FSDSStackStarter.h"
#include "Dom/JsonObject.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "SFSDSBenchRuns"

// Always qualified: other UI files in the same unity blob have their own colours and fonts.
namespace RunsUi
{
	const FLinearColor Ink = FLinearColor::FromSRGBColor(FColor(232, 232, 236));
	const FLinearColor Muted = FLinearColor::FromSRGBColor(FColor(150, 150, 160));
	const FLinearColor Good = FLinearColor::FromSRGBColor(FColor(74, 222, 128));
	const FLinearColor Bad = FLinearColor::FromSRGBColor(FColor(248, 113, 113));
	const FLinearColor Button = FLinearColor::FromSRGBColor(FColor(130, 130, 145));

	FSlateFontInfo Font(int32 Size, const TCHAR* Weight = TEXT("Regular"))
	{
		return FCoreStyle::GetDefaultFontStyle(Weight, Size);
	}

	FString When(const FString& Iso)
	{
		FDateTime Utc;
		if (!FDateTime::ParseIso8601(*Iso, Utc)) return FString();
		return (Utc + (FDateTime::Now() - FDateTime::UtcNow())).ToString(TEXT("%Y-%m-%d %H:%M"));
	}
}

void SFSDSBenchRuns::Construct(const FArguments& InArgs)
{
	IsActive = InArgs._IsActive;
	Client = InArgs._Client;
	ChildSlot
	[
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(STextBlock)
			.Text_Lambda([this]() { return FText::FromString(OpenNote.IsEmpty() ? Note : OpenNote); })
			.Visibility_Lambda([this]() { return Note.IsEmpty() && OpenNote.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
			.Font(RunsUi::Font(10)).ColorAndOpacity(RunsUi::Muted).AutoWrapText(true)
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
		[
			SAssignNew(List, SVerticalBox)
		]
	];
	RegisterActiveTimer(0.5f, FWidgetActiveTimerDelegate::CreateSP(this, &SFSDSBenchRuns::Poll));
}

EActiveTimerReturnType SFSDSBenchRuns::Poll(double, float)
{
	const bool bActive = IsActive.Get(false);
	const double T = FPlatformTime::Seconds();
	if (bActive && !bFetching && (!bWasActive || T >= Next)) Fetch();
	bWasActive = bActive;
	return EActiveTimerReturnType::Continue;
}

void SFSDSBenchRuns::Fetch()
{
	Next = FPlatformTime::Seconds() + 5.0;
	if (!Client.IsValid()) { Note = TEXT("No Mission Control backend configured."); return; }
	bFetching = true;
	TWeakPtr<SFSDSBenchRuns> Weak = SharedThis(this);
	// Longer than the client's usual 3 s: with the benchweb out of reach the backend waits for it first.
	Client->Get(TEXT("/api/bench/queue?limit=30"), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchRuns> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		Self->bFetching = false;
		const TSharedPtr<FJsonObject> O = R.Object();
		const TArray<TSharedPtr<FJsonValue>>* Jobs = nullptr;
		if (!R.Ok() || !O.IsValid() || !O->TryGetArrayField(TEXT("jobs"), Jobs))
		{
			Self->Note = R.Reached() ? FString::Printf(TEXT("Couldn't list the benchmark runs: %s"), *R.Error)
				: FString(TEXT("Mission Control's backend isn't running (START brings it up): benchmark runs show once it is."));
			return;
		}
		FString BwError;
		const TSharedPtr<FJsonObject>* Bw = nullptr;
		if (O->TryGetObjectField(TEXT("benchweb"), Bw)) (*Bw)->TryGetStringField(TEXT("error"), BwError);
		TArray<FRun> Runs;
		FString Shown;
		for (const TSharedPtr<FJsonValue>& V : *Jobs)
		{
			const TSharedPtr<FJsonObject>* J = nullptr;
			if (!V.IsValid() || !V->TryGetObject(J)) continue;
			FRun Run;
			(*J)->TryGetStringField(TEXT("id"), Run.Id);
			(*J)->TryGetStringField(TEXT("name"), Run.Name);
			(*J)->TryGetStringField(TEXT("state"), Run.State);
			(*J)->TryGetStringField(TEXT("created"), Run.Created);
			(*J)->TryGetStringField(TEXT("target"), Run.Target);
			(*J)->TryGetStringField(TEXT("runner"), Run.Runner);
			(*J)->TryGetStringField(TEXT("url"), Run.Url);
			Shown += Run.Id + Run.State + Run.Url + TEXT("\n");
			Runs.Add(MoveTemp(Run));
		}
		Self->Note = !BwError.IsEmpty() ? FString::Printf(TEXT("Runs on runners aren't listed: %s"), *BwError)
			: Runs.Num() == 0 ? FString(TEXT("No benchmark runs yet: queue one on the Benchmarks page.")) : FString();
		Self->Runs = MoveTemp(Runs);
		if (Shown != Self->Shown)
		{
			Self->Shown = Shown;
			Self->Rebuild();
		}
	}, 15.f);
}

void SFSDSBenchRuns::Rebuild()
{
	List->ClearChildren();
	for (const FRun& Run : Runs)
	{
		const bool bFinished = Run.State == TEXT("done") || Run.State == TEXT("failed") || Run.State == TEXT("cancelled");
		const bool bRunner = Run.Target == TEXT("runner");
		const FString Where = !bRunner ? FString(TEXT("this PC"))
			: Run.Runner.IsEmpty() ? FString(TEXT("a runner")) : Run.Runner;
		List->AddSlot().AutoHeight().Padding(0, 0, 0, 6)
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, 0.04f))
			.Padding(FMargin(12.f, 8.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock).Text(FText::FromString(Run.Name.IsEmpty() ? Run.Id : Run.Name))
						.Font(RunsUi::Font(11, TEXT("Bold"))).ColorAndOpacity(RunsUi::Ink)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 0)
					[
						SNew(STextBlock).Text(FText::FromString(RunsUi::When(Run.Created) + TEXT("  ·  ") + Where))
						.Font(RunsUi::Font(9)).ColorAndOpacity(RunsUi::Muted)
					]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8, 0)
				[
					SNew(STextBlock).Text(FText::FromString(Run.State)).Font(RunsUi::Font(10, TEXT("Bold")))
					.ColorAndOpacity(Run.State == TEXT("done") ? RunsUi::Good : Run.State == TEXT("failed") ? RunsUi::Bad : RunsUi::Muted)
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SButton)
					.Visibility(bFinished && (!bRunner || !Run.Url.IsEmpty()) ? EVisibility::Visible : EVisibility::Hidden)
					.IsEnabled_Lambda([this]() { return Opening.IsEmpty(); })
					.ButtonColorAndOpacity(RunsUi::Button)
					.OnClicked_Lambda([this, Run]() { Open(Run); return FReply::Handled(); })
					[
						SNew(STextBlock)
						.Text_Lambda([this, Id = Run.Id]() { return Opening == Id ? LOCTEXT("Opening", "Opening...") : LOCTEXT("Open", "Open results"); })
						.Font(RunsUi::Font(10)).ColorAndOpacity(RunsUi::Ink)
					]
				]
			]
		];
	}
}

void SFSDSBenchRuns::Open(const FRun& Run)
{
	OpenNote.Reset();
	if (Run.Target == TEXT("runner"))
	{
		FPlatformProcess::LaunchURL(*Run.Url, nullptr, nullptr);
		return;
	}
	if (!Client.IsValid()) return;
	Opening = Run.Id;
	TWeakPtr<SFSDSBenchRuns> Weak = SharedThis(this);
	// The first time, the reports are made too: that can take a while.
	Client->Post(FString::Printf(TEXT("/api/bench/results/%s/page"), *FFSDSMissionControlClient::EncodeSegment(Run.Id)),
		MakeShared<FJsonObject>(), [Weak, Id = Run.Id](const FFSDSMcReply& R)
		{
			TSharedPtr<SFSDSBenchRuns> Self = Weak.Pin();
			if (!Self.IsValid()) return;
			Self->Opening.Reset();
			const TSharedPtr<FJsonObject> O = R.Object();
			FString File;
			if (!R.Ok() || !O.IsValid() || !O->TryGetStringField(TEXT("file"), File))
			{
				Self->OpenNote = R.Code == 404 && R.Error.Contains(TEXT("Not Found"))
					? FString(TEXT("Mission Control is an older version: rebuild it (docker compose up -d --build mission_control_backend)."))
					: R.Reached() ? FString::Printf(TEXT("Couldn't open the results: %s"), *R.Error)
					: FString(TEXT("Mission Control's backend isn't running (START brings it up)."));
				return;
			}
			// The backend writes it in the results folder, which this PC has at the same place in the repository.
			const FString Repo = FFSDSStackStarter::FindComposeDir();
			const FString Path = FPaths::ConvertRelativePathToFull(
				FPaths::Combine(Repo, TEXT("tools/sim_benchmark/results/.bench/queue"), Id, File));
			if (Repo.IsEmpty() || !FPaths::FileExists(Path))
			{
				Self->OpenNote = FString::Printf(TEXT("The results page was written, but this sim can't find it: %s"), *Path);
				return;
			}
			FPlatformProcess::LaunchFileInDefaultExternalApplication(*Path);
		}, 320.f);
}

#undef LOCTEXT_NAMESPACE
