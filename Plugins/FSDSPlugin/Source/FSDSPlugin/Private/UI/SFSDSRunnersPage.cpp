#include "UI/SFSDSRunnersPage.h"

#include "UI/FSDSMissionControlClient.h"
#include "UI/FSDSWidgets.h"

#include "HAL/PlatformTime.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWrapBox.h"

#define LOCTEXT_NAMESPACE "FSDSRunnersPage"

// Always qualified: the UI files share unity blobs.
namespace RunnersUi
{
	const TCHAR* const Jobs[][2] = { { TEXT("benchmark"), TEXT("Benchmarks") }, { TEXT("vhil_suite"), TEXT("VHIL suite") },
		{ TEXT("release_build"), TEXT("Release builds") } };

	FString Str(const TSharedPtr<FJsonObject>& O, const TCHAR* Key)
	{
		FString S;
		if (O.IsValid()) O->TryGetStringField(Key, S);
		return S;
	}

	int32 Int(const TSharedPtr<FJsonObject>& O, const TCHAR* Key)
	{
		int32 N = 0;
		if (O.IsValid()) O->TryGetNumberField(Key, N);
		return N;
	}

	bool Flag(const TSharedPtr<FJsonObject>& O, const TCHAR* Key)
	{
		bool b = false;
		if (O.IsValid()) O->TryGetBoolField(Key, b);
		return b;
	}

	TArray<FString> Offers(const TSharedPtr<FJsonObject>& O)
	{
		TArray<FString> Out;
		if (O.IsValid()) O->TryGetStringArrayField(TEXT("offers"), Out);
		return Out;
	}

	FString State(const TSharedPtr<FJsonObject>& R)
	{
		const TSharedPtr<FJsonObject>* Busy = nullptr;
		if (!Flag(R, TEXT("online"))) return TEXT("offline");
		if (Flag(R, TEXT("paused"))) return TEXT("paused");
		if (R->TryGetObjectField(TEXT("busy"), Busy)) return FString::Printf(TEXT("running job %d"), Int(*Busy, TEXT("id")));
		return TEXT("ready");
	}

	FString OfferText(const TSharedPtr<FJsonObject>& R)
	{
		const TArray<FString> Has = Offers(R);
		TArray<FString> Out;
		for (const auto& J : Jobs) if (Has.Contains(J[0])) Out.Add(J[1]);
		return Out.Num() ? FString::Join(Out, TEXT(", ")) : FString(TEXT("nothing"));
	}
}

void SFSDSRunnersPage::Construct(const FArguments& InArgs)
{
	Client = InArgs._Client;
	IsActive = InArgs._IsActive;
	OnThisPc = InArgs._OnThisPc;
	ChildSlot
	[
		SNew(SScrollBox)
		+ SScrollBox::Slot() [ SAssignNew(Body, SVerticalBox) ]
	];
	Rebuild();
	RegisterActiveTimer(0.5f, FWidgetActiveTimerDelegate::CreateSP(this, &SFSDSRunnersPage::Poll));
}

EActiveTimerReturnType SFSDSRunnersPage::Poll(double, float)
{
	if (IsActive.Get(true) && FPlatformTime::Seconds() - FetchedAt > 10.0) Fetch();
	return EActiveTimerReturnType::Continue;
}

void SFSDSRunnersPage::Fetch()
{
	FetchedAt = FPlatformTime::Seconds();
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSRunnersPage> Weak = SharedThis(this);
	Client->Get(TEXT("/api/bench/benchweb/runner-list"), [Weak](const FFSDSMcReply& Reply)
	{
		TSharedPtr<SFSDSRunnersPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		const TSharedPtr<FJsonObject> O = Reply.Object();
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		TArray<TSharedPtr<FJsonObject>> Found;
		FString Signature;
		if (Reply.Ok() && O.IsValid() && O->TryGetArrayField(TEXT("runners"), List))
		{
			Self->Me = RunnersUi::Int(O, TEXT("me"));
			Signature = TEXT("ok");
			for (const TSharedPtr<FJsonValue>& V : *List)
			{
				const TSharedPtr<FJsonObject> R = V.IsValid() ? V->AsObject() : nullptr;
				if (!R.IsValid()) continue;
				Found.Add(R);
				// only what is shown, so a heartbeat doesn't redraw the page under a name being typed
				Signature += FString::Printf(TEXT("|%d %s %s %s %s %d"), RunnersUi::Int(R, TEXT("id")), *RunnersUi::Str(R, TEXT("name")),
					*RunnersUi::State(R), *RunnersUi::Str(R, TEXT("access")), *RunnersUi::OfferText(R), RunnersUi::Int(R, TEXT("queued")));
			}
		}
		else
		{
			Signature = TEXT("Sign in with GitHub (top bar) to see the team's runners.");
			Self->Note = Signature;
		}
		if (Signature == Self->Seen) return;
		if (Found.Num() || Signature == TEXT("ok")) Self->Note.Reset();
		Self->Seen = Signature;
		Self->Runners = MoveTemp(Found);
		Self->Rebuild();
	});
}

void SFSDSRunnersPage::Done(const FFSDSMcReply& Reply)
{
	Note = Reply.Ok() ? FString() : FString(TEXT("The benchweb didn't accept that change."));
	Seen.Reset();
	Rebuild();
	Fetch();
}

void SFSDSRunnersPage::Change(int32 Id, const TSharedRef<FJsonObject>& Fields, const TCHAR* Suffix)
{
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSRunnersPage> Weak = SharedThis(this);
	Client->Post(FString::Printf(TEXT("/api/bench/benchweb/runners/%d%s"), Id, Suffix), Fields, [Weak](const FFSDSMcReply& Reply)
	{
		if (TSharedPtr<SFSDSRunnersPage> Self = Weak.Pin()) Self->Done(Reply);
	});
}

void SFSDSRunnersPage::Remove(int32 Id)
{
	if (Removing != Id)
	{
		Removing = Id;
		Rebuild();
		return;
	}
	Removing = 0;
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSRunnersPage> Weak = SharedThis(this);
	Client->Delete(FString::Printf(TEXT("/api/bench/benchweb/runners/%d"), Id), [Weak](const FFSDSMcReply& Reply)
	{
		if (TSharedPtr<SFSDSRunnersPage> Self = Weak.Pin()) Self->Done(Reply);
	});
}

TSharedRef<SWidget> SFSDSRunnersPage::Card(const TSharedPtr<FJsonObject>& R)
{
	const int32 Id = RunnersUi::Int(R, TEXT("id"));
	const bool bPaused = RunnersUi::Flag(R, TEXT("paused"));
	const bool bTeam = RunnersUi::Str(R, TEXT("access")) == TEXT("team");
	const TArray<FString> Has = RunnersUi::Offers(R);

	// who may use it and what it takes go together, so each change sends both
	auto Settings = [this, Id](bool bForTeam, const TArray<FString>& Takes)
	{
		TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("access"), bForTeam ? TEXT("team") : TEXT("owner"));
		TArray<TSharedPtr<FJsonValue>> List;
		for (const FString& T : Takes) List.Add(MakeShared<FJsonValueString>(T));
		O->SetArrayField(TEXT("job_types"), List);
		Change(Id, O, TEXT("/settings"));
	};

	const TSharedRef<SWrapBox> Who = SNew(SWrapBox).UseAllottedSize(true);
	for (const bool bForTeam : { false, true })
	{
		Who->AddSlot().Padding(0, 0, 6, 0)
		[
			FSDSUi::Choice(bForTeam ? LOCTEXT("Team", "The whole team") : LOCTEXT("Owner", "Only me"),
				[bTeam, bForTeam]() { return bTeam == bForTeam; }, [Settings, bForTeam, Has]() { Settings(bForTeam, Has); })
		];
	}
	const TSharedRef<SWrapBox> What = SNew(SWrapBox).UseAllottedSize(true);
	for (const auto& J : RunnersUi::Jobs)
	{
		const FString Key = J[0];
		What->AddSlot().Padding(0, 0, 6, 0)
		[
			FSDSUi::Choice(FText::FromString(J[1]), [Has, Key]() { return Has.Contains(Key); },
				[Settings, bTeam, Has, Key]()
				{
					TArray<FString> Takes = Has;
					if (Takes.Remove(Key) == 0) Takes.Add(Key);
					Settings(bTeam, Takes);
				})
		];
	}

	TSharedPtr<SEditableTextBox> Name;
	const TSharedRef<SWidget> NameBox = SNew(SBox).WidthOverride(220.f)
		[ SAssignNew(Name, SEditableTextBox).Text(FText::FromString(RunnersUi::Str(R, TEXT("name")))) ];

	return FSDSUi::Box(SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			FSDSUi::Text(FText::FromString(RunnersUi::Str(R, TEXT("name")) + TEXT("   ") + RunnersUi::State(R)), 13,
				FSlateColor(FLinearColor::White), TEXT("Title"))
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 8, 0, 0)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0)
			[
				FSDSUi::Button(bPaused ? LOCTEXT("Resume", "Resume") : LOCTEXT("Pause", "Pause"), FSDSUi::EKind::Plain,
					[this, Id, bPaused]()
					{
						TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
						O->SetBoolField(TEXT("paused"), !bPaused);
						Change(Id, O);
					})
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0) [ NameBox ]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0)
			[
				FSDSUi::Button(LOCTEXT("Rename", "Rename"), FSDSUi::EKind::Plain, [this, Id, Name]()
				{
					const FString New = Name.IsValid() ? Name->GetText().ToString().TrimStartAndEnd() : FString();
					if (New.IsEmpty()) return;
					TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
					O->SetStringField(TEXT("name"), New);
					Change(Id, O);
				})
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				FSDSUi::Button(Removing == Id ? LOCTEXT("RemoveAgain", "Click again to remove") : LOCTEXT("Remove", "Remove"),
					FSDSUi::EKind::Bad, [this, Id]() { Remove(Id); })
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 10, 0, 4) [ FSDSUi::Label(LOCTEXT("Who", "WHO CAN SEND JOBS")) ]
		+ SVerticalBox::Slot().AutoHeight() [ Who ]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 10, 0, 4) [ FSDSUi::Label(LOCTEXT("What", "WHAT IT DOES")) ]
		+ SVerticalBox::Slot().AutoHeight() [ What ]);
}

void SFSDSRunnersPage::Rebuild()
{
	if (!Body.IsValid()) return;
	Body->ClearChildren();
	Body->AddSlot().AutoHeight().Padding(0, 0, 0, 8) [ FSDSUi::Title(LOCTEXT("Title", "Runners")) ];

	const TSharedRef<SWrapBox> Views = SNew(SWrapBox).UseAllottedSize(true);
	const FText Names[] = { LOCTEXT("All", "Runners"), LOCTEXT("Add", "Add a runner"), LOCTEXT("Mine", "My runners") };
	for (int32 I = 0; I < 3; ++I)
	{
		Views->AddSlot().Padding(0, 0, 6, 0)
		[
			FSDSUi::Choice(Names[I], [this, I]() { return View == I; }, [this, I]() { View = I; Removing = 0; Rebuild(); })
		];
	}
	Body->AddSlot().AutoHeight().Padding(0, 0, 0, 12) [ Views ];
	if (!Note.IsEmpty()) Body->AddSlot().AutoHeight().Padding(0, 0, 0, 8) [ FSDSUi::Muted(FText::FromString(Note)) ];

	if (View == 1)
	{
		Body->AddSlot().AutoHeight().Padding(0, 0, 0, 8)
		[
			FSDSUi::Text(LOCTEXT("AddAbout", "Lend a PC to the team: it takes the jobs you allow, one at a time. Open the sim on that PC and use Make this PC a runner."))
		];
		Body->AddSlot().AutoHeight().HAlign(HAlign_Left)
		[
			FSDSUi::Button(LOCTEXT("ThisPc", "Set up this PC"), FSDSUi::EKind::Go, [this]() { OnThisPc.ExecuteIfBound(); })
		];
		return;
	}

	int32 Shown = 0;
	for (const TSharedPtr<FJsonObject>& R : Runners)
	{
		if (View == 2 && RunnersUi::Int(R, TEXT("owner_id")) != Me) continue;
		++Shown;
		if (View == 2)
		{
			Body->AddSlot().AutoHeight().Padding(0, 0, 0, 10) [ Card(R) ];
			continue;
		}
		Body->AddSlot().AutoHeight().Padding(0, 0, 0, 6)
		[
			FSDSUi::Box(SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.2f) [ FSDSUi::Text(FText::FromString(RunnersUi::Str(R, TEXT("name"))), 11) ]
				+ SHorizontalBox::Slot().FillWidth(0.8f) [ FSDSUi::Muted(FText::FromString(RunnersUi::Str(R, TEXT("owner")))) ]
				+ SHorizontalBox::Slot().FillWidth(0.8f) [ FSDSUi::Text(FText::FromString(RunnersUi::State(R))) ]
				+ SHorizontalBox::Slot().FillWidth(1.4f) [ FSDSUi::Muted(FText::FromString(RunnersUi::OfferText(R))) ]
				+ SHorizontalBox::Slot().FillWidth(0.6f)
				[
					FSDSUi::Muted(FText::FromString(RunnersUi::Str(R, TEXT("access")) == TEXT("team") ? TEXT("team") : TEXT("owner only")))
				]
				+ SHorizontalBox::Slot().FillWidth(0.5f)
				[
					FSDSUi::Muted(FText::FromString(FString::Printf(TEXT("%d waiting"), RunnersUi::Int(R, TEXT("queued")))))
				])
		];
	}
	if (Shown == 0 && Note.IsEmpty())
	{
		Body->AddSlot().AutoHeight()
		[
			FSDSUi::Muted(View == 2 ? LOCTEXT("NoneMine", "You haven't added a runner yet.") : LOCTEXT("None", "No runners to show yet."))
		];
	}
}

#undef LOCTEXT_NAMESPACE
