#include "UI/SFSDSReleasesPage.h"

#include "Dom/JsonObject.h"
#include "UI/FSDSMissionControlClient.h"

#include "UI/FSDSUpdater.h"
#include "UI/FSDSRunnerLink.h"
#include "UI/FSDSWidgets.h"

#include "Dom/JsonObject.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Widgets/Layout/SScrollBox.h"

#define LOCTEXT_NAMESPACE "FSDSReleasesPage"

// Always qualified: the UI files share unity blobs.
namespace ReleasesUi
{
	constexpr double KeepS = 600.0;   // ask GitHub again after this long
	constexpr int32 MaxChanges = 40;
	const TCHAR* const Web = TEXT("https://github.com/isc-fs/IFSSIM/releases");

	TSharedRef<SWidget> Row(std::initializer_list<TPair<FString, FLinearColor>> Cells, const FLinearColor& Fill)
	{
		TSharedRef<SHorizontalBox> Box = SNew(SHorizontalBox);
		for (const TPair<FString, FLinearColor>& C : Cells)
		{
			Box->AddSlot().FillWidth(1.f) [ FSDSUi::Text(FText::FromString(C.Key), 10, FSlateColor(C.Value)) ];
		}
		return SNew(SBorder).BorderImage(FSDSUi::White()).BorderBackgroundColor(Fill).Padding(FMargin(10.f, 5.f)) [ Box ];
	}
}

void SFSDSReleasesPage::Construct(const FArguments& InArgs)
{
	Client = InArgs._Client;
	IsActive = InArgs._IsActive;
	ChildSlot
	[
		SNew(SScrollBox)
		+ SScrollBox::Slot() [ SAssignNew(Body, SVerticalBox) ]
	];
	Rebuild();
	RegisterActiveTimer(0.5f, FWidgetActiveTimerDelegate::CreateSP(this, &SFSDSReleasesPage::Poll));
}

EActiveTimerReturnType SFSDSReleasesPage::Poll(double, float)
{
	if (!IsActive.Get(true)) return EActiveTimerReturnType::Continue;
	if (FetchedAt == 0.0 || FPlatformTime::Seconds() - FetchedAt > ReleasesUi::KeepS) FetchReleases();
	if (FPlatformTime::Seconds() - MissingAt > 15.0) FetchMissing();
	if (ShownChannel != (int32)FFSDSUpdater::Get().GetChannel())
	{
		ShownChannel = (int32)FFSDSUpdater::Get().GetChannel();
		Chosen.Reset();
		ChangesFor.Reset();
		FetchChanges();
		Rebuild();
	}
	return EActiveTimerReturnType::Continue;
}

const SFSDSReleasesPage::FRelease* SFSDSReleasesPage::Newest() const
{
	const bool bLatest = FFSDSUpdater::Get().GetChannel() == FFSDSUpdater::EChannel::Latest;
	const FRelease* Best = nullptr;
	for (const FRelease& R : Releases)
	{
		if (bLatest ? R.Tag != TEXT("latest-dev") : R.bPre) continue;
		if (!Best || R.Date > Best->Date) Best = &R;
	}
	return Best;
}

const SFSDSReleasesPage::FRelease* SFSDSReleasesPage::Picked() const
{
	for (const FRelease& R : Releases) if (R.Tag == Chosen) return &R;
	return Newest();
}

bool SFSDSReleasesPage::IsThisSim(const FRelease& R)
{
	const FString Mine = FFSDSUpdater::Get().BuildCommit();
	if (Mine.IsEmpty()) return false;
	if (R.Tag == TEXT("latest-dev")) return !R.AssetCommit.IsEmpty() && (Mine.StartsWith(R.AssetCommit) || R.AssetCommit.StartsWith(Mine));
	return R.Tag == TEXT("v") + FFSDSUpdater::Get().BuildVersion();
}

void SFSDSReleasesPage::FetchReleases()
{
	if (bAsking) return;
	bAsking = true;
	FetchedAt = FPlatformTime::Seconds();
	TWeakPtr<SFSDSReleasesPage> Weak = SharedThis(this);
	FFSDSUpdater::Get().GithubGet(TEXT("/releases?per_page=15"), [Weak](int32 Code, const FString& Text)
	{
		TSharedPtr<SFSDSReleasesPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		Self->bAsking = false;
		TArray<TSharedPtr<FJsonValue>> List;
		if (Code != 200 || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), List))
		{
			Self->ReleasesNote = Code == 0 ? FString(TEXT("Couldn't reach GitHub.")) : FString::Printf(TEXT("GitHub answered %d."), Code);
			Self->Rebuild();
			return;
		}
		Self->ReleasesNote.Reset();
		Self->Releases.Reset();
		for (const TSharedPtr<FJsonValue>& V : List)
		{
			const TSharedPtr<FJsonObject> O = V.IsValid() ? V->AsObject() : nullptr;
			bool bDraft = false;
			if (!O.IsValid() || (O->TryGetBoolField(TEXT("draft"), bDraft) && bDraft)) continue;
			FRelease R;
			O->TryGetStringField(TEXT("tag_name"), R.Tag);
			O->TryGetStringField(TEXT("html_url"), R.Url);
			O->TryGetStringField(TEXT("published_at"), R.Date);
			R.Date.LeftInline(10);
			O->TryGetBoolField(TEXT("prerelease"), R.bPre);
			const TArray<TSharedPtr<FJsonValue>>* Assets = nullptr;
			if (O->TryGetArrayField(TEXT("assets"), Assets))
			{
				for (const TSharedPtr<FJsonValue>& A : *Assets)
				{
					FString Name;
					const TSharedPtr<FJsonObject> AO = A.IsValid() ? A->AsObject() : nullptr;
					if (!AO.IsValid() || !AO->TryGetStringField(TEXT("name"), Name) || !Name.EndsWith(TEXT(".zip"))) continue;
					R.bLinux |= Name.Contains(TEXT("Linux"));
					R.bWindows |= Name.Contains(TEXT("Windows"));
					R.bMac |= Name.Contains(TEXT("macOS"));
					if (Name.Contains(FFSDSUpdater::PlatformName()) || R.AssetCommit.IsEmpty()) R.AssetCommit = FFSDSUpdater::AssetCommit(Name);
				}
			}
			Self->Releases.Add(MoveTemp(R));
		}
		Self->FetchChanges();
		Self->Rebuild();
	});
}

void SFSDSReleasesPage::FetchMissing()
{
	MissingAt = FPlatformTime::Seconds();
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSReleasesPage> Weak = SharedThis(this);
	Client->Get(TEXT("/api/bench/benchweb/releases"), [Weak](const FFSDSMcReply& Reply)
	{
		TSharedPtr<SFSDSReleasesPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		const TSharedPtr<FJsonObject> O = Reply.Object();
		Self->Missing.Reset();
		Self->MissingNote.Reset();
		if (!Reply.Ok() || !O.IsValid())
		{
			Self->MissingNote = TEXT("Sign in with GitHub (top bar) to build a missing zip from here.");
			Self->Rebuild();
			return;
		}
		auto Read = [&Self](const TSharedPtr<FJsonObject>& Release)
		{
			FString Tag;
			const TArray<TSharedPtr<FJsonValue>>* Cells = nullptr;
			if (!Release.IsValid() || !Release->TryGetStringField(TEXT("tag"), Tag) || !Release->TryGetArrayField(TEXT("cells"), Cells)) return;
			for (const TSharedPtr<FJsonValue>& V : *Cells)
			{
				const TSharedPtr<FJsonObject> C = V->AsObject();
				const TArray<TSharedPtr<FJsonValue>>* Runners = nullptr;
				if (!C.IsValid()) continue;
				// this system's alone: the others' are on the benchweb
				FString Label, Why;
				if (!C->TryGetStringField(TEXT("label"), Label) || Label != FFSDSUpdater::PlatformName()) continue;
				const bool bCan = C->TryGetArrayField(TEXT("runners"), Runners);
				if (!bCan && !C->TryGetStringField(TEXT("note"), Why)) continue;   // it has its zip
				FMissing M;
				M.Tag = Tag;
				M.Os = Label;
				M.Note = Why;
				C->TryGetBoolField(TEXT("old"), M.bOld);
				const TSharedPtr<FJsonObject>* Busy = nullptr;
				if (C->TryGetObjectField(TEXT("building"), Busy))
				{
					FString State, On;
					(*Busy)->TryGetStringField(TEXT("state"), State);
					(*Busy)->TryGetStringField(TEXT("runner"), On);
					M.Building = FString::Printf(TEXT("%s on %s: see Jobs on the benchweb."), *State, *On);
				}
				if (bCan && Runners->Num() > 0)
				{
					const TSharedPtr<FJsonObject> First = (*Runners)[0]->AsObject();
					First->TryGetStringField(TEXT("name"), M.Runner);
					First->TryGetNumberField(TEXT("id"), M.RunnerId);
				}
				Self->Missing.Add(MoveTemp(M));
			}
		};
		const TSharedPtr<FJsonObject>* Dev = nullptr;
		if (O->TryGetObjectField(TEXT("dev"), Dev)) Read(*Dev);
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (O->TryGetArrayField(TEXT("releases"), List))
			for (const TSharedPtr<FJsonValue>& V : *List) Read(V->AsObject());
		Self->bMissingRead = true;
		Self->Rebuild();
	});
}

void SFSDSReleasesPage::Build(const FMissing& M)
{
	const TSharedPtr<FJsonObject> Body_ = MakeShared<FJsonObject>();
	Body_->SetStringField(TEXT("tag"), M.Tag);
	Body_->SetNumberField(TEXT("runner_id"), M.RunnerId);
	TWeakPtr<SFSDSReleasesPage> Weak = SharedThis(this);
	Client->Post(TEXT("/api/bench/benchweb/releases/build"), Body_, [Weak, Tag = M.Tag](const FFSDSMcReply& Reply)
	{
		TSharedPtr<SFSDSReleasesPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		Self->BuildNote = Reply.Ok() ? FString::Printf(TEXT("Queued: %s is being built. Follow it in Jobs on the benchweb."), *Tag) : Reply.Error;
		Self->MissingAt = 0.0;
		Self->Rebuild();
	});
}

void SFSDSReleasesPage::FetchChanges()
{
	const FString Mine = FFSDSUpdater::Get().BuildCommit();
	const FRelease* N = Newest();
	if (Mine.IsEmpty() || !N || ChangesFor == N->Tag) return;
	ChangesFor = N->Tag;
	Changes.Reset();
	ChangesNote = TEXT("Asking GitHub...");
	TWeakPtr<SFSDSReleasesPage> Weak = SharedThis(this);
	FFSDSUpdater::Get().GithubGet(FString::Printf(TEXT("/compare/%s...%s"), *Mine, *N->Tag), [Weak, Tag = N->Tag](int32 Code, const FString& Text)
	{
		TSharedPtr<SFSDSReleasesPage> Self = Weak.Pin();
		if (!Self.IsValid() || Self->ChangesFor != Tag) return;
		TSharedPtr<FJsonObject> O;
		const TArray<TSharedPtr<FJsonValue>>* Commits = nullptr;
		if (Code != 200 || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), O) || !O.IsValid()
			|| !O->TryGetArrayField(TEXT("commits"), Commits))
		{
			Self->ChangesNote = Code == 404 ? FString(TEXT("GitHub doesn't know this build's commit: nothing to compare."))
				: Code == 0 ? FString(TEXT("Couldn't reach GitHub.")) : FString::Printf(TEXT("GitHub answered %d."), Code);
			Self->Rebuild();
			return;
		}
		// oldest first: show the newest
		for (int32 i = Commits->Num() - 1; i >= 0 && Self->Changes.Num() < ReleasesUi::MaxChanges; --i)
		{
			const TSharedPtr<FJsonObject> C = (*Commits)[i]->AsObject();
			const TSharedPtr<FJsonObject>* Inner = nullptr;
			FString Message;
			if (!C.IsValid() || !C->TryGetObjectField(TEXT("commit"), Inner) || !(*Inner)->TryGetStringField(TEXT("message"), Message)) continue;
			int32 Line = INDEX_NONE;
			if (Message.FindChar(TEXT('\n'), Line)) Message.LeftInline(Line);
			Self->Changes.Add(MoveTemp(Message));
		}
		double Total = 0.0;
		O->TryGetNumberField(TEXT("total_commits"), Total);
		Self->ChangesNote = Self->Changes.Num() == 0 ? FString(TEXT("Nothing newer than this build."))
			: (int32)Total > Self->Changes.Num() ? FString::Printf(TEXT("And %d older."), (int32)Total - Self->Changes.Num()) : FString();
		Self->Rebuild();
	});
}

void SFSDSReleasesPage::Rebuild()
{
	if (!Body.IsValid()) return;
	Body->ClearChildren();
	FFSDSUpdater& U = FFSDSUpdater::Get();
	const FRelease* N = Newest();
	const bool bLatest = U.GetChannel() == FFSDSUpdater::EChannel::Latest;

	auto Card = [](const FText& Label, TSharedRef<SWidget> Big, TSharedRef<SWidget> Small) -> TSharedRef<SWidget>
	{
		return FSDSUi::Box(SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight() [ FSDSUi::Label(Label) ]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 4) [ Big ]
			+ SVerticalBox::Slot().AutoHeight() [ Small ]);
	};
	const FString Mine = U.BuildCommit();
	const FString ThisBig = Mine.IsEmpty() ? FString(TEXT("Built here")) : U.BuildVersion() + TEXT(" · ") + Mine.Left(8);
	const FString ThisSmall = Mine.IsEmpty() ? FString(TEXT("No build.json: not a published build, so it doesn't update itself."))
		: U.BuildTime().ToString(TEXT("%Y-%m-%d")) + TEXT(" · ") + FFSDSUpdater::PlatformName();
	const FString NewBig = !N ? FString(TEXT("-")) : N->Tag + (bLatest && !N->AssetCommit.IsEmpty() ? TEXT(" · ") + N->AssetCommit : FString());

	Body->AddSlot().AutoHeight().Padding(0, 0, 0, 8) [ FSDSUi::Title(LOCTEXT("Title", "Releases")) ];
	Body->AddSlot().AutoHeight()
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0, 0, 12, 0)
		[
			Card(LOCTEXT("ThisSim", "THIS SIM"), FSDSUi::Text(FText::FromString(ThisBig), 15, FSlateColor(FLinearColor::White), TEXT("Title")),
				FSDSUi::Muted(FText::FromString(ThisSmall)))
		]
		+ SHorizontalBox::Slot().FillWidth(1.f)
		[
			Card(bLatest ? LOCTEXT("NewestDev", "NEWEST DEV BUILD") : LOCTEXT("NewestStable", "NEWEST RELEASE"),
				FSDSUi::Text(FText::FromString(NewBig), 15, FSlateColor(FLinearColor::White), TEXT("Title")),
				FSDSUi::Text(TAttribute<FText>::CreateLambda([Date = N ? N->Date : FString()]()
					{
						const FString S = FFSDSUpdater::Get().StatusText();
						return FText::FromString(S.IsEmpty() ? Date : S);
					}), 10, TAttribute<FSlateColor>::CreateLambda([]()
					{
						const FFSDSUpdater& Up = FFSDSUpdater::Get();
						return FSlateColor(Up.GetState() == FFSDSUpdater::EState::Failed ? FSDSTheme::Bad : Up.HasUpdate() ? FSDSTheme::Warn : FSDSTheme::Muted);
					})))
		]
	];

	TSharedRef<SHorizontalBox> Bar = SNew(SHorizontalBox);
	auto Add = [&Bar](TSharedRef<SWidget> W, float Right = 6.f) { Bar->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, Right, 0) [ W ]; };
	Add(FSDSUi::Muted(LOCTEXT("Builds", "Builds")), 10.f);
	Add(FSDSUi::Choice(LOCTEXT("Stable", "Stable"), []() { return FFSDSUpdater::Get().GetChannel() == FFSDSUpdater::EChannel::Stable; },
		[]() { FFSDSUpdater::Get().SetChannel(FFSDSUpdater::EChannel::Stable); }, LOCTEXT("StableTip", "The tagged releases.")));
	Add(FSDSUi::Choice(LOCTEXT("Latest", "Latest"), []() { return FFSDSUpdater::Get().GetChannel() == FFSDSUpdater::EChannel::Latest; },
		[]() { FFSDSUpdater::Get().SetChannel(FFSDSUpdater::EChannel::Latest); }, LOCTEXT("LatestTip", "The last build of dev: newer, less tested.")), 14.f);
	// Windows only: the updater swaps the sim's folder. Not under a team job: it restarts the sim.
	const TAttribute<bool> Free = TAttribute<bool>::CreateLambda([]() { return !FFSDSRunnerLink::Get().Using(); });
	const TSharedRef<FString> Armed = MakeShared<FString>();
	const TSharedRef<double> ArmedUntil = MakeShared<double>(0.0);
	const auto Installable = [this]()
	{
		const FRelease* P = Picked();
		return PLATFORM_WINDOWS && !FFSDSUpdater::Get().BuildCommit().IsEmpty() && P && P->bWindows && !IsThisSim(*P)
			? EVisibility::Visible : EVisibility::Collapsed;
	};
	Add(SNew(SBox).IsEnabled(Free).Visibility_Lambda(Installable)
		[ FSDSUi::Button(TAttribute<FText>::CreateLambda([this, Armed, ArmedUntil]()
			{
				const FRelease* P = Picked();
				const FString Tag = P ? P->Tag : FString();
				if (*Armed == Tag && FPlatformTime::Seconds() < *ArmedUntil) return LOCTEXT("SwitchSure", "Click again to install and restart");
				return FText::Format(LOCTEXT("Switch", "Switch to {0}"), FText::FromString(Tag));
			}), FSDSUi::EKind::Go, [this, Armed, ArmedUntil]()
			{
				const FRelease* P = Picked();
				if (!P) return;
				if (*Armed == P->Tag && FPlatformTime::Seconds() < *ArmedUntil) FFSDSUpdater::Get().Install(P->Tag);
				else
				{
					*Armed = P->Tag;
					*ArmedUntil = FPlatformTime::Seconds() + 5.0;
				}
			}) ]);
	Add(SNew(SBox).IsEnabled(Free).Visibility_Lambda([]() { return FFSDSUpdater::Get().CanRollBack() ? EVisibility::Visible : EVisibility::Collapsed; })
		[ FSDSUi::Button(LOCTEXT("Back", "Back to the previous build"), FSDSUi::EKind::Plain, []() { FFSDSUpdater::Get().RollBack(); }) ]);
	Add(FSDSUi::Button(LOCTEXT("Check", "Check for new builds"), FSDSUi::EKind::Plain, [this]()
	{
		FFSDSUpdater::Get().Check(/*bInteractive=*/true);
		FetchedAt = 0.0;
		ChangesFor.Reset();
	}));
	Add(FSDSUi::Button(LOCTEXT("Download", "View on GitHub"), FSDSUi::EKind::Plain, [this]()
	{
		const FRelease* P = Picked();
		FPlatformProcess::LaunchURL(P && !P->Url.IsEmpty() ? *P->Url : ReleasesUi::Web, nullptr, nullptr);
	}));
	Body->AddSlot().AutoHeight().Padding(0, 10) [ Bar ];
	Body->AddSlot().AutoHeight()
	[
		SNew(SBox).Visibility_Lambda(Installable)
		[ FSDSUi::Muted(LOCTEXT("SwitchHint", "Installing restarts the sim. An older build may not have this page: to come back you would download the newer zip from GitHub.")) ]
	];
#if !PLATFORM_WINDOWS
	Body->AddSlot().AutoHeight() [ FSDSUi::Muted(LOCTEXT("Manual", "This system doesn't update itself: download the zip and unzip it over a new folder.")) ];
#endif

	if (!Mine.IsEmpty())
	{
		Body->AddSlot().AutoHeight().Padding(0, 14, 0, 6) [ FSDSUi::Text(LOCTEXT("Changed", "What changed since yours"), 13, FSlateColor(FLinearColor::White), TEXT("Title")) ];
		TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
		for (const FString& C : Changes) List->AddSlot().AutoHeight().Padding(0, 1) [ FSDSUi::Text(FText::FromString(C)) ];
		if (!ChangesNote.IsEmpty()) List->AddSlot().AutoHeight().Padding(0, 4, 0, 0) [ FSDSUi::Muted(FText::FromString(ChangesNote)) ];
		Body->AddSlot().AutoHeight() [ FSDSUi::Box(List) ];
	}

	Body->AddSlot().AutoHeight().Padding(0, 14, 0, 6) [ FSDSUi::Text(LOCTEXT("Missing", "Build a missing zip"), 13, FSlateColor(FLinearColor::White), TEXT("Title")) ];
	Body->AddSlot().AutoHeight() [ FSDSUi::Muted(FText::Format(LOCTEXT("Needs", "Building needs a runner with Unreal Engine 5.8 that is online and has Release builds on ({0}). "
		"It publishes the zip for the whole team, and downloads the sim's assets only the first time."),
		PLATFORM_WINDOWS ? LOCTEXT("NeedsHere", "Settings, Benchweb and runner") : LOCTEXT("NeedsThere", "Runners, on the benchweb"))) ];
	if (!BuildNote.IsEmpty()) Body->AddSlot().AutoHeight().Padding(0, 4) [ FSDSUi::Text(FText::FromString(BuildNote)) ];
	if (!MissingNote.IsEmpty()) Body->AddSlot().AutoHeight().Padding(0, 4) [ FSDSUi::Muted(FText::FromString(MissingNote)) ];
	if (bMissingRead && MissingNote.IsEmpty() && !Missing.ContainsByPredicate([](const FMissing& M) { return M.Note.IsEmpty(); }))
	{
		Body->AddSlot().AutoHeight().Padding(0, 4) [ FSDSUi::Text(FText::Format(LOCTEXT("NothingMissing",
			"Nothing to build for {0}: the dev build matches dev, and every release that can be built has its zip."),
			FText::FromString(FFSDSUpdater::PlatformName()))) ];
	}
	for (const FMissing& M : Missing)
	{
		const FString What = FString::Printf(TEXT("%s · %s: %s"), *M.Tag, *M.Os, M.bOld ? TEXT("older than dev") : TEXT("no zip yet"));
		TSharedRef<SWidget> Action = SNullWidget::NullWidget;
		if (!M.Note.IsEmpty()) Action = FSDSUi::Muted(LOCTEXT("TooOld", "from before the build script: it can't be built this way"));
		else if (!M.Building.IsEmpty()) Action = FSDSUi::Muted(FText::FromString(M.Building));
		else if (M.RunnerId <= 0) Action = FSDSUi::Muted(LOCTEXT("NoRunner", "No runner can build it now."));
		else
		{
			// asked twice: it publishes
			const TSharedRef<double> Until = MakeShared<double>(0.0);
			Action = FSDSUi::Button(TAttribute<FText>::CreateLambda([Until, Runner = M.Runner]()
				{
					return FPlatformTime::Seconds() < *Until ? LOCTEXT("BuildSure", "Click again to build and publish")
						: FText::Format(LOCTEXT("BuildOn", "Build on {0}"), FText::FromString(Runner));
				}), FSDSUi::EKind::Plain, [this, Until, M]()
				{
					if (FPlatformTime::Seconds() < *Until) { *Until = 0.0; Build(M); }
					else *Until = FPlatformTime::Seconds() + 5.0;
				});
		}
		Body->AddSlot().AutoHeight().Padding(0, 3)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 12, 0) [ FSDSUi::Text(FText::FromString(What)) ]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center) [ Action ]
		];
	}

	Body->AddSlot().AutoHeight().Padding(0, 14, 0, 6) [ FSDSUi::Text(LOCTEXT("All", "All releases"), 13, FSlateColor(FLinearColor::White), TEXT("Title")) ];
	if (!ReleasesNote.IsEmpty()) Body->AddSlot().AutoHeight() [ FSDSUi::Text(FText::FromString(ReleasesNote), 10, FSlateColor(FSDSTheme::Bad)) ];
	else if (Releases.Num() == 0) Body->AddSlot().AutoHeight() [ FSDSUi::Muted(LOCTEXT("Asking", "Asking GitHub...")) ];
	else
	{
		const FLinearColor W = FLinearColor::White;
		auto WithPick = [](TSharedRef<SWidget> Cells, TSharedRef<SWidget> Pick) -> TSharedRef<SWidget>
		{
			return SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f) [ Cells ]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8, 0, 0, 0) [ SNew(SBox).WidthOverride(120.f) [ Pick ] ];
		};
#if PLATFORM_WINDOWS
		Body->AddSlot().AutoHeight().Padding(0, 0, 0, 4) [ FSDSUi::Muted(LOCTEXT("Pick", "Pick a release, then use the green button above.")) ];
#endif
		Body->AddSlot().AutoHeight()
		[
			WithPick(ReleasesUi::Row({ { TEXT("RELEASE"), W }, { TEXT("DATE"), W }, { TEXT("LINUX"), W }, { TEXT("WINDOWS"), W }, { TEXT("MACOS"), W } }, FSDSTheme::Green),
				SNullWidget::NullWidget)
		];
		int32 i = 0;
		for (const FRelease& R : Releases)
		{
			auto Zip = [](bool b) { return TPair<FString, FLinearColor>(b ? TEXT("zip") : TEXT("missing"), b ? FSDSTheme::Good : FSDSTheme::Muted); };
			TSharedRef<SWidget> Pick = SNullWidget::NullWidget;
			if (IsThisSim(R)) Pick = FSDSUi::Muted(LOCTEXT("Yours", "yours"));
			else if (R.bWindows && PLATFORM_WINDOWS)
				Pick = FSDSUi::Choice(LOCTEXT("Select", "Select"), [this, Tag = R.Tag]() { const FRelease* P = Picked(); return P && P->Tag == Tag; },
					[this, Tag = R.Tag]() { Chosen = Tag; });
			Body->AddSlot().AutoHeight()
			[
				WithPick(ReleasesUi::Row({ { R.Tag, FSDSTheme::Ink }, { R.Date, FSDSTheme::Ink }, Zip(R.bLinux), Zip(R.bWindows), Zip(R.bMac) },
					i++ % 2 ? FSDSTheme::Soft : FSDSTheme::Card), Pick)
			];
		}
	}
}

#undef LOCTEXT_NAMESPACE
