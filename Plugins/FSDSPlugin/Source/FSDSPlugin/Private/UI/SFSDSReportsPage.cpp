#include "UI/SFSDSReportsPage.h"

#include "UI/FSDSMissionControlClient.h"
#include "UI/FSDSWidgets.h"

#include "HAL/PlatformTime.h"
#include "Widgets/Layout/SScrollBox.h"

#define LOCTEXT_NAMESPACE "FSDSReportsPage"

// Always qualified: the UI files share unity blobs.
namespace ReportsUi
{
	FString Str(const TSharedPtr<FJsonObject>& O, const TCHAR* Key)
	{
		FString S;
		if (O.IsValid()) O->TryGetStringField(Key, S);
		return S;
	}

	TArray<TSharedPtr<FJsonValue>> List(const TSharedPtr<FJsonObject>& O, const TCHAR* Key)
	{
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		return O.IsValid() && O->TryGetArrayField(Key, A) ? *A : TArray<TSharedPtr<FJsonValue>>();
	}
}

void SFSDSReportsPage::Construct(const FArguments& InArgs)
{
	Client = InArgs._Client;
	IsActive = InArgs._IsActive;
	ChildSlot
	[
		SNew(SScrollBox)
		+ SScrollBox::Slot() [ SAssignNew(Body, SVerticalBox) ]
	];
	Rebuild();
	RegisterActiveTimer(0.5f, FWidgetActiveTimerDelegate::CreateSP(this, &SFSDSReportsPage::Poll));
}

EActiveTimerReturnType SFSDSReportsPage::Poll(double, float)
{
	// often while there is nothing to show, so a sign-in is picked up
	const double Every = Note.IsEmpty() ? 60.0 : 10.0;
	if (IsActive.Get(true) && (FetchedAt == 0.0 || FPlatformTime::Seconds() - FetchedAt > Every)) Fetch();
	return EActiveTimerReturnType::Continue;
}

void SFSDSReportsPage::Fetch()
{
	FetchedAt = FPlatformTime::Seconds();
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSReportsPage> Weak = SharedThis(this);
	Client->Get(TEXT("/api/bench/benchweb/reports"), [Weak](const FFSDSMcReply& Reply)
	{
		TSharedPtr<SFSDSReportsPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		const TSharedPtr<FJsonObject> O = Reply.Object();
		Self->Reports.Reset();
		if (!Reply.Ok() || !O.IsValid())
		{
			Self->Note = TEXT("Sign in with GitHub (top bar) to see the team's reports.");
		}
		else
		{
			Self->Note.Reset();
			Self->Url = ReportsUi::Str(O, TEXT("url"));
			for (const TSharedPtr<FJsonValue>& V : ReportsUi::List(O, TEXT("reports")))
			{
				if (V.IsValid() && V->AsObject().IsValid()) Self->Reports.Add(V->AsObject());
			}
			// the ones there is something to look at first, as the benchweb does
			Self->Reports.StableSort([](const TSharedPtr<FJsonObject>& A, const TSharedPtr<FJsonObject>& B)
			{
				return ReportsUi::List(A, TEXT("jobs")).Num() > 0 && ReportsUi::List(B, TEXT("jobs")).Num() == 0;
			});
		}
		Self->Rebuild();
	}, 15.f);
}

void SFSDSReportsPage::Rebuild()
{
	if (!Body.IsValid()) return;
	Body->ClearChildren();
	Body->AddSlot().AutoHeight().Padding(0, 0, 0, 8) [ FSDSUi::Title(LOCTEXT("Title", "Reports")) ];
	Body->AddSlot().AutoHeight().Padding(0, 0, 0, 12)
	[
		FSDSUi::Muted(LOCTEXT("About", "A report turns a benchmark's results into charts. The runner makes it at the end of the job; pick a job to see its charts in the benchweb."))
	];
	if (!Note.IsEmpty())
	{
		Body->AddSlot().AutoHeight() [ FSDSUi::Muted(FText::FromString(Note)) ];
		return;
	}
	for (const TSharedPtr<FJsonObject>& R : Reports)
	{
		const TSharedRef<SVerticalBox> Card = SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				FSDSUi::Text(FText::FromString(ReportsUi::Str(R, TEXT("title"))), 13, FSlateColor(FLinearColor::White), TEXT("Title"))
			];
		const FString About = ReportsUi::Str(R, TEXT("about"));
		if (!About.IsEmpty()) Card->AddSlot().AutoHeight().Padding(0, 4, 0, 0) [ FSDSUi::Muted(FText::FromString(About)) ];

		const TArray<TSharedPtr<FJsonValue>> Jobs = ReportsUi::List(R, TEXT("jobs"));
		if (Jobs.Num() == 0) Card->AddSlot().AutoHeight().Padding(0, 6, 0, 0) [ FSDSUi::Muted(LOCTEXT("NoJob", "No job has made it yet.")) ];
		for (const TSharedPtr<FJsonValue>& V : Jobs)
		{
			const TSharedPtr<FJsonObject> J = V.IsValid() ? V->AsObject() : nullptr;
			if (!J.IsValid()) continue;
			int32 Id = 0;
			J->TryGetNumberField(TEXT("id"), Id);
			bool bError = false;
			FString Error;
			J->TryGetBoolField(TEXT("error"), bError);
			bError |= J->TryGetStringField(TEXT("error"), Error) && !Error.IsEmpty();
			TArray<FString> What = { FString::Printf(TEXT("#%d %s"), Id, *ReportsUi::Str(J, TEXT("label"))) };
			if (bError) What.Add(TEXT("couldn't be made"));
			else for (const TCHAR* Key : { TEXT("title"), TEXT("subject") })
			{
				const FString S = ReportsUi::Str(J, Key);
				if (!S.IsEmpty()) What.Add(S);
			}
			for (const TCHAR* Key : { TEXT("runner"), TEXT("when") })
			{
				const FString S = ReportsUi::Str(J, Key);
				if (!S.IsEmpty()) What.Add(FCString::Strcmp(Key, TEXT("when")) == 0 ? FSDSUi::When(S) : S);
			}
			const FString Page = FString::Printf(TEXT("%s/jobs/%d#reports"), *Url, Id);
			Card->AddSlot().AutoHeight().HAlign(HAlign_Left).Padding(0, 4, 0, 0)
			[
				FSDSUi::LinkButton(FText::FromString(FString::Join(What, TEXT(" · "))),
					[Page]() { FPlatformProcess::LaunchURL(*Page, nullptr, nullptr); })
			];
		}
		Body->AddSlot().AutoHeight().Padding(0, 0, 0, 10) [ FSDSUi::Box(Card) ];
	}
	if (Reports.Num() == 0) Body->AddSlot().AutoHeight() [ FSDSUi::Muted(LOCTEXT("None", "IFSSIM lists no reports yet.")) ];
}

#undef LOCTEXT_NAMESPACE
