#include "UI/SFSDSWebPage.h"

#include "UI/FSDSMissionControlClient.h"
#include "UI/FSDSWidgets.h"
#include "UI/SFSDSBenchPage.h"

#include "HAL/PlatformTime.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWrapBox.h"

#define LOCTEXT_NAMESPACE "FSDSWebPage"

// Always qualified: the UI files share unity blobs.
namespace WebUi
{
	const TCHAR* const Days[] = { TEXT("Monday"), TEXT("Tuesday"), TEXT("Wednesday"), TEXT("Thursday"), TEXT("Friday"),
		TEXT("Saturday"), TEXT("Sunday") };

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

	TSharedPtr<FJsonObject> Obj(const TSharedPtr<FJsonObject>& O, const TCHAR* Key)
	{
		const TSharedPtr<FJsonObject>* Found = nullptr;
		return O.IsValid() && O->TryGetObjectField(Key, Found) ? *Found : nullptr;
	}

	/** The objects of a list field. */
	TArray<TSharedPtr<FJsonObject>> Rows(const TSharedPtr<FJsonObject>& O, const TCHAR* Key)
	{
		TArray<TSharedPtr<FJsonObject>> Out;
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (O.IsValid() && O->TryGetArrayField(Key, A))
		{
			for (const TSharedPtr<FJsonValue>& V : *A)
			{
				const TSharedPtr<FJsonObject>* Row = nullptr;
				if (V.IsValid() && V->TryGetObject(Row)) Out.Add(*Row);
			}
		}
		return Out;
	}

	TSharedRef<FJsonObject> One(const TCHAR* Key, const TSharedPtr<FJsonValue>& Value)
	{
		TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetField(Key, Value);
		return O;
	}
}

void SFSDSWebPage::Construct(const FArguments& InArgs)
{
	Kind = InArgs._Kind;
	Client = InArgs._Client;
	Bench = InArgs._Bench;
	IsActive = InArgs._IsActive;
	OnLaunchPage = InArgs._OnLaunchPage;
	Note = TEXT("Reading from the benchweb...");
	SAssignNew(Input, SEditableTextBox)
		.HintText(Kind == EKind::Compare ? LOCTEXT("JobsHint", "job numbers, e.g. 86, 101") : LOCTEXT("NameHint", "name"));
	ChildSlot
	[
		SNew(SScrollBox)
		+ SScrollBox::Slot() [ SAssignNew(Body, SVerticalBox) ]
	];
	Rebuild();
	RegisterActiveTimer(0.5f, FWidgetActiveTimerDelegate::CreateSP(this, &SFSDSWebPage::Poll));
}

EActiveTimerReturnType SFSDSWebPage::Poll(double, float)
{
	const double Every = Data.IsValid() ? 30.0 : 10.0;
	if (IsActive.Get(true) && (FetchedAt == 0.0 || FPlatformTime::Seconds() - FetchedAt > Every)) Fetch();
	return EActiveTimerReturnType::Continue;
}

void SFSDSWebPage::Fetch()
{
	FetchedAt = FPlatformTime::Seconds();
	if (!Client.IsValid()) return;
	if (Kind == EKind::Compare && Jobs.IsEmpty())
	{
		if (!Note.IsEmpty()) { Note.Reset(); Rebuild(); }
		return;
	}
	const TCHAR* const What = Kind == EKind::Presets ? TEXT("presets") : Kind == EKind::Season ? TEXT("season")
		: Kind == EKind::Compare ? TEXT("compare") : TEXT("access");
	FString Path = FString::Printf(TEXT("/api/bench/benchweb/page/%s"), What);
	if (Kind == EKind::Compare) Path += TEXT("?jobs=") + Jobs;
	TWeakPtr<SFSDSWebPage> Weak = SharedThis(this);
	Client->Get(Path, [Weak](const FFSDSMcReply& Reply)
	{
		TSharedPtr<SFSDSWebPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		const TSharedPtr<FJsonObject> O = Reply.Object();
		const bool bOk = Reply.Ok() && O.IsValid();
		FString Now;
		if (bOk) FJsonSerializer::Serialize(O.ToSharedRef(), TJsonWriterFactory<>::Create(&Now));
		// redrawn only on a change
		if (bOk && Now == Self->Seen) return;
		Self->Seen = Now;
		Self->Data = bOk ? O : nullptr;
		Self->Note = bOk ? FString()
			: Self->Kind == EKind::Compare ? FString(TEXT("Couldn't compare those: check the job numbers, and that you are signed in."))
			: FString(TEXT("Sign in with GitHub (top bar) to see this."));
		Self->Rebuild();
	}, 20.f);
}

void SFSDSWebPage::Send(const FString& Path, const TSharedRef<FJsonObject>& Fields)
{
	if (!Client.IsValid()) return;
	Said.Reset();
	TWeakPtr<SFSDSWebPage> Weak = SharedThis(this);
	Client->Post(Path, Fields, [Weak](const FFSDSMcReply& Reply)
	{
		TSharedPtr<SFSDSWebPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		Self->Said = Reply.Ok() ? TEXT("Done.") : TEXT("The benchweb didn't accept that.");
		Self->Seen.Reset();
		Self->Rebuild();
		Self->Fetch();
	});
}

bool SFSDSWebPage::Sure(const FString& What)
{
	if (Asked == What)
	{
		Asked.Reset();
		return true;
	}
	Asked = What;
	Rebuild();
	return false;
}

void SFSDSWebPage::Line(const FString& Text, bool bMuted)
{
	Body->AddSlot().AutoHeight().Padding(0, 0, 0, 6)
	[
		bMuted ? FSDSUi::Muted(FText::FromString(Text)) : FSDSUi::Text(FText::FromString(Text))
	];
}

void SFSDSWebPage::Rebuild()
{
	if (!Body.IsValid()) return;
	Body->ClearChildren();
	const FText Title = Kind == EKind::Presets ? LOCTEXT("Presets", "Presets") : Kind == EKind::Season ? LOCTEXT("Season", "Season")
		: Kind == EKind::Compare ? LOCTEXT("Compare", "Compare") : LOCTEXT("Access", "Who can do what");
	Body->AddSlot().AutoHeight().Padding(0, 0, 0, 8) [ FSDSUi::Title(Title) ];
	if (!Note.IsEmpty()) Line(Note, true);
	if (!Said.IsEmpty()) Line(Said, true);
	if (Kind == EKind::Compare) Compare();
	else if (!Data.IsValid()) return;
	else if (Kind == EKind::Presets) Presets();
	else if (Kind == EKind::Season) Season();
	else Access();
}

// ------------------------------------------------------------------ presets
void SFSDSWebPage::AddPreset(const TSharedPtr<FJsonObject>& Preset)
{
	const TSharedPtr<FJsonObject> Spec = WebUi::Obj(Preset, TEXT("spec"));
	if (!Spec.IsValid() || !Bench.IsValid()) return;
	const FString Name = WebUi::Str(Preset, TEXT("name"));
	TArray<TSharedPtr<FJsonObject>> Items = WebUi::Rows(Spec, TEXT("items"));
	int32 Added = 0;
	if (Items.Num() == 0 && Spec->HasField(TEXT("benchmarks"))) { Bench->AddSpec(Spec, Name); ++Added; }
	for (const TSharedPtr<FJsonObject>& Item : Items)
	{
		const TSharedPtr<FJsonObject> S = WebUi::Obj(Item, TEXT("spec"));
		// a vHIL suite is not something the sim launches
		if (S.IsValid() && S->HasField(TEXT("benchmarks"))) { Bench->AddSpec(S, Name); ++Added; }
	}
	if (Added > 0) OnLaunchPage.ExecuteIfBound();
	else { Said = TEXT("That preset has nothing the sim can run."); Rebuild(); }
}

void SFSDSWebPage::SaveCart()
{
	const FString Name = Input->GetText().ToString().TrimStartAndEnd();
	const TArray<TSharedPtr<FJsonObject>> Specs = Bench.IsValid() ? Bench->CartSpecs() : TArray<TSharedPtr<FJsonObject>>();
	if (Name.IsEmpty() || Specs.Num() == 0)
	{
		Said = Specs.Num() == 0 ? TEXT("The cart on Launch is empty.") : TEXT("Give the preset a name.");
		Rebuild();
		return;
	}
	TSharedPtr<FJsonObject> Spec = Specs[0];
	if (Specs.Num() > 1)
	{
		TArray<TSharedPtr<FJsonValue>> Items;
		for (const TSharedPtr<FJsonObject>& S : Specs)
		{
			TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
			Item->SetStringField(TEXT("type"), TEXT("benchmark"));
			Item->SetObjectField(TEXT("spec"), S);
			Items.Add(MakeShared<FJsonValueObject>(Item));
		}
		Spec = MakeShared<FJsonObject>();
		Spec->SetArrayField(TEXT("items"), Items);
	}
	TSharedRef<FJsonObject> Fields = MakeShared<FJsonObject>();
	Fields->SetStringField(TEXT("name"), Name.Left(60));
	Fields->SetObjectField(TEXT("spec"), Spec);
	Send(TEXT("/api/bench/benchweb/presets"), Fields);
}

void SFSDSWebPage::Presets()
{
	Line(TEXT("A preset keeps tests and their settings, not the code or the runner."), true);
	Body->AddSlot().AutoHeight().Padding(0, 0, 0, 12)
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0) [ SNew(SBox).WidthOverride(260.f) [ Input.ToSharedRef() ] ]
		+ SHorizontalBox::Slot().AutoWidth()
		[
			FSDSUi::Button(LOCTEXT("SaveCart", "Save the Launch cart"), FSDSUi::EKind::Go, [this]() { SaveCart(); })
		]
	];
	const bool bAdmin = WebUi::Flag(Data, TEXT("admin"));
	for (const bool bMine : { true, false })
	{
		Body->AddSlot().AutoHeight().Padding(0, 6, 0, 6)
		[
			FSDSUi::Label(bMine ? LOCTEXT("Yours", "YOURS") : LOCTEXT("FromTeam", "FROM THE TEAM"))
		];
		int32 Shown = 0;
		for (const TSharedPtr<FJsonObject>& P : WebUi::Rows(Data, TEXT("presets")))
		{
			if (WebUi::Flag(P, TEXT("mine")) != bMine) continue;
			++Shown;
			const int32 Id = WebUi::Int(P, TEXT("id"));
			const FString Name = WebUi::Str(P, TEXT("name"));
			const bool bShared = WebUi::Flag(P, TEXT("shared"));
			const FString Path = FString::Printf(TEXT("/api/bench/benchweb/presets/%d"), Id);
			const TSharedRef<SWrapBox> Buttons = SNew(SWrapBox).UseAllottedSize(true);
			auto Add = [&Buttons](const FText& Label, FSDSUi::EKind Look, TFunction<void()> Do)
			{
				Buttons->AddSlot().Padding(0, 0, 6, 0) [ FSDSUi::Button(Label, Look, MoveTemp(Do)) ];
			};
			Add(LOCTEXT("AddOnLaunch", "Add on Launch"), FSDSUi::EKind::Go, [this, P]() { AddPreset(P); });
			Add(LOCTEXT("Duplicate", "Duplicate"), FSDSUi::EKind::Plain, [this, Path]()
			{
				Send(Path, WebUi::One(TEXT("action"), MakeShared<FJsonValueString>(TEXT("copy"))));
			});
			if (bMine || bAdmin)
			{
				Add(bShared ? LOCTEXT("Unshare", "Stop sharing") : LOCTEXT("Share", "Share with the team"), FSDSUi::EKind::Plain,
					[this, Path, bShared]() { Send(Path, WebUi::One(TEXT("shared"), MakeShared<FJsonValueBoolean>(!bShared))); });
				Add(LOCTEXT("RenameTo", "Rename to the name above"), FSDSUi::EKind::Plain, [this, Path]()
				{
					const FString New = Input->GetText().ToString().TrimStartAndEnd();
					if (!New.IsEmpty()) Send(Path, WebUi::One(TEXT("name"), MakeShared<FJsonValueString>(New.Left(60))));
				});
				Add(Asked == Path ? LOCTEXT("DeleteAgain", "Click again to delete") : LOCTEXT("Delete", "Delete"), FSDSUi::EKind::Bad,
					[this, Path]()
					{
						if (Sure(Path)) Send(Path, WebUi::One(TEXT("action"), MakeShared<FJsonValueString>(TEXT("delete"))));
					});
			}
			Body->AddSlot().AutoHeight().Padding(0, 0, 0, 8)
			[
				FSDSUi::Box(SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight() [ FSDSUi::Text(FText::FromString(Name), 12) ]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 6)
					[
						FSDSUi::Muted(FText::FromString(FString::Printf(TEXT("by %s · %s"), *WebUi::Str(P, TEXT("owner")),
							bShared ? TEXT("shared with the team") : TEXT("private"))))
					]
					+ SVerticalBox::Slot().AutoHeight() [ Buttons ])
			];
		}
		if (Shown == 0) Line(bMine ? TEXT("None yet.") : TEXT("Nobody has shared one yet."), true);
	}
}

// ------------------------------------------------------------------ season
void SFSDSWebPage::Season()
{
	const TSharedPtr<FJsonObject> C = WebUi::Obj(Data, TEXT("schedule"));
	const int32 Day = FMath::Clamp(WebUi::Int(C, TEXT("day")), 0, 6);
	const int32 Hour = WebUi::Int(C, TEXT("hour"));
	const bool bPaused = WebUi::Flag(C, TEXT("paused"));
	const FString Runner = WebUi::Str(C, TEXT("runner"));
	Line(FString::Printf(TEXT("Missions, extensive, on dev of IFSSIM and of the pipeline: every %s at %02d:00, Spain time, on %s. %s"),
		WebUi::Days[Day], Hour, Runner.IsEmpty() ? TEXT("a runner not picked yet") : *Runner,
		bPaused ? TEXT("Paused.") : *(TEXT("Next: ") + FSDSUi::When(WebUi::Str(C, TEXT("next"))) + TEXT("."))));

	if (WebUi::Flag(Data, TEXT("admin")))
	{
		const TSharedRef<SWrapBox> Buttons = SNew(SWrapBox).UseAllottedSize(true);
		auto Add = [&Buttons](const FText& Label, FSDSUi::EKind Look, TFunction<void()> Do)
		{
			Buttons->AddSlot().Padding(0, 0, 6, 6) [ FSDSUi::Button(Label, Look, MoveTemp(Do)) ];
		};
		auto Set = [this](const TCHAR* Key, const TSharedPtr<FJsonValue>& V) { Send(TEXT("/api/bench/benchweb/season"), WebUi::One(Key, V)); };
		Add(bPaused ? LOCTEXT("Resume", "Resume") : LOCTEXT("Pause", "Pause"), FSDSUi::EKind::Plain,
			[Set, bPaused]() { Set(TEXT("paused"), MakeShared<FJsonValueBoolean>(!bPaused)); });
		Add(LOCTEXT("NextDay", "Next day"), FSDSUi::EKind::Plain, [Set, Day]() { Set(TEXT("day"), MakeShared<FJsonValueNumber>((Day + 1) % 7)); });
		Add(LOCTEXT("Earlier", "An hour earlier"), FSDSUi::EKind::Plain,
			[Set, Hour]() { Set(TEXT("hour"), MakeShared<FJsonValueNumber>((Hour + 23) % 24)); });
		Add(LOCTEXT("Later", "An hour later"), FSDSUi::EKind::Plain,
			[Set, Hour]() { Set(TEXT("hour"), MakeShared<FJsonValueNumber>((Hour + 1) % 24)); });
		for (const TSharedPtr<FJsonObject>& R : WebUi::Rows(Data, TEXT("runners")))
		{
			const int32 Id = WebUi::Int(R, TEXT("id"));
			if (Id == WebUi::Int(C, TEXT("runner_id"))) continue;
			Add(FText::FromString(TEXT("Run it on ") + WebUi::Str(R, TEXT("name"))), FSDSUi::EKind::Plain,
				[Set, Id]() { Set(TEXT("runner_id"), MakeShared<FJsonValueNumber>(Id)); });
		}
		Add(Asked == TEXT("start") ? LOCTEXT("StartAgain", "Click again to queue it") : LOCTEXT("Start", "Start now"), FSDSUi::EKind::Go,
			[this]() { if (Sure(TEXT("start"))) Send(TEXT("/api/bench/benchweb/season/start"), MakeShared<FJsonObject>()); });
		Body->AddSlot().AutoHeight().Padding(0, 0, 0, 8) [ Buttons ];
	}

	TMap<int32, FString> When;
	for (const TSharedPtr<FJsonObject>& W : WebUi::Rows(Data, TEXT("weeks")))
	{
		When.Add(WebUi::Int(W, TEXT("job")), WebUi::Str(W, TEXT("when")));
	}
	const TSharedPtr<FJsonObject> Metrics = WebUi::Obj(Data, TEXT("metrics"));
	const TArray<TSharedPtr<FJsonObject>> Scenarios = WebUi::Rows(Data, TEXT("scenarios"));
	for (const TSharedPtr<FJsonObject>& Sc : Scenarios)
	{
		Body->AddSlot().AutoHeight().Padding(0, 10, 0, 4) [ FSDSUi::Label(FText::FromString(WebUi::Str(Sc, TEXT("scenario")))) ];
		for (const TSharedPtr<FJsonObject>& Row : WebUi::Rows(Sc, TEXT("rows")))
		{
			const int32 Job = WebUi::Int(Row, TEXT("job"));
			FString Text = FString::Printf(TEXT("%s  #%d  finished %d of %d"), *When.FindRef(Job), Job,
				WebUi::Int(Row, TEXT("finished")), WebUi::Int(Row, TEXT("total")));
			const TSharedPtr<FJsonObject> Means = WebUi::Obj(Row, TEXT("mean"));
			if (Means.IsValid())
			{
				for (const auto& KV : Means->Values)
				{
					const FString Key(*KV.Key);
					const FString Label = WebUi::Str(WebUi::Obj(Metrics, *Key), TEXT("label"));
					double V = 0.0;
					if (KV.Value.IsValid() && KV.Value->TryGetNumber(V))
						Text += FString::Printf(TEXT("  ·  %s %.2f"), Label.IsEmpty() ? *Key : *Label, V);
				}
			}
			Line(Text);
		}
	}
	if (Scenarios.Num() == 0) Line(TEXT("No scheduled run has results yet."), true);
}

// ------------------------------------------------------------------ compare
void SFSDSWebPage::Compare()
{
	Body->AddSlot().AutoHeight().Padding(0, 0, 0, 10)
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0) [ SNew(SBox).WidthOverride(260.f) [ Input.ToSharedRef() ] ]
		+ SHorizontalBox::Slot().AutoWidth()
		[
			FSDSUi::Button(LOCTEXT("DoCompare", "Compare"), FSDSUi::EKind::Go, [this]()
			{
				TArray<FString> Parts;
				Input->GetText().ToString().Replace(TEXT("#"), TEXT("")).Replace(TEXT(" "), TEXT(",")).ParseIntoArray(Parts, TEXT(","));
				Parts.RemoveAll([](const FString& P) { return FCString::Atoi(*P) <= 0; });
				Jobs = FString::Join(Parts, TEXT(","));
				Data.Reset();
				Seen.Reset();
				Note = Jobs.IsEmpty() ? TEXT("Write the job numbers to compare.") : TEXT("Reading from the benchweb...");
				Rebuild();
				Fetch();
			})
		]
	];
	if (!Data.IsValid())
	{
		Line(TEXT("The first job is the baseline. Job numbers are on the Jobs page."), true);
		return;
	}
	const TArray<TSharedPtr<FJsonObject>> List = WebUi::Rows(Data, TEXT("jobs"));
	for (int32 I = 0; I < List.Num(); ++I)
	{
		Line(FString::Printf(TEXT("#%d %s%s  ·  %s"), WebUi::Int(List[I], TEXT("id")), *WebUi::Str(List[I], TEXT("label")),
			I == 0 && List.Num() > 1 ? TEXT("  (baseline)") : TEXT(""), *WebUi::Str(List[I], TEXT("runner"))));
	}
	const TSharedPtr<FJsonObject> Metrics = WebUi::Obj(Data, TEXT("metrics"));
	for (const TSharedPtr<FJsonObject>& Sc : WebUi::Rows(Data, TEXT("scenarios")))
	{
		Body->AddSlot().AutoHeight().Padding(0, 10, 0, 4) [ FSDSUi::Label(FText::FromString(WebUi::Str(Sc, TEXT("scenario")))) ];
		const TSharedPtr<FJsonObject> Finished = WebUi::Obj(Sc, TEXT("finished"));
		const TSharedPtr<FJsonObject> Verdicts = WebUi::Obj(Sc, TEXT("verdicts"));
		int32 Changed = 0;
		for (const TSharedPtr<FJsonObject>& Job : List)
		{
			const FString Id = FString::FromInt(WebUi::Int(Job, TEXT("id")));
			const FString Done = WebUi::Str(Finished, *Id);
			if (!Done.IsEmpty()) Line(FString::Printf(TEXT("#%s finished %s"), *Id, *Done));
			const TSharedPtr<FJsonObject> Got = WebUi::Obj(Verdicts, *Id);
			if (!Got.IsValid()) continue;
			for (const auto& KV : Got->Values)
			{
				const FString Key(*KV.Key);
				const TSharedPtr<FJsonObject>* V = nullptr;
				if (!KV.Value.IsValid() || !KV.Value->TryGetObject(V)) continue;
				const FString Verdict = WebUi::Str(*V, TEXT("verdict"));
				if (Verdict != TEXT("better") && Verdict != TEXT("worse")) continue;
				++Changed;
				const FString Label = WebUi::Str(WebUi::Obj(Metrics, *Key), TEXT("label"));
				Line(FString::Printf(TEXT("#%s %s: %s %s"), *Id, *Verdict.ToUpper(), Label.IsEmpty() ? *Key : *Label,
					*WebUi::Str(*V, TEXT("diff_text"))));
			}
		}
		if (Changed == 0 && List.Num() > 1) Line(TEXT("Nothing is clearly better or worse."), true);
	}
}

// ------------------------------------------------------------------ who can do what
void SFSDSWebPage::Access()
{
	const TSharedPtr<FJsonObject> Groups = WebUi::Obj(Data, TEXT("groups"));
	auto Group = [&Groups](const FString& Role) { return WebUi::Str(WebUi::Obj(Groups, *Role), TEXT("name")); };
	Line(FString::Printf(TEXT("You are in %s. Groups are GitHub teams; to join one, ask an admin."), *Group(WebUi::Str(Data, TEXT("level")))));
	for (const TSharedPtr<FJsonObject>& T : WebUi::Rows(Data, TEXT("tabs")))
	{
		const bool bOpen = WebUi::Flag(T, TEXT("may_open")), bAct = WebUi::Flag(T, TEXT("may_act"));
		const FString Acts = WebUi::Str(T, TEXT("acts"));
		Body->AddSlot().AutoHeight().Padding(0, 0, 0, 6)
		[
			FSDSUi::Box(SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					FSDSUi::Text(FText::FromString(WebUi::Str(T, TEXT("title")) + TEXT("   ")
						+ (!bOpen ? TEXT("no access") : !Acts.IsEmpty() && !bAct ? TEXT("look only") : !Acts.IsEmpty() ? TEXT("open and act") : TEXT("open"))), 11)
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					FSDSUi::Muted(FText::FromString(FString::Printf(TEXT("Opened by %s. %s"), *Group(WebUi::Str(T, TEXT("opens"))),
						Acts.IsEmpty() ? TEXT("Nothing to change, only to look at.") : *(Group(Acts) + TEXT(": ") + WebUi::Str(T, TEXT("does"))))))
				])
		];
	}
}

#undef LOCTEXT_NAMESPACE
