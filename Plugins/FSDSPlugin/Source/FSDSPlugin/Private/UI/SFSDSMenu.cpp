#include "UI/SFSDSMenu.h"

#include "HAL/CriticalSection.h"

#include "UI/FSDSRunnerLink.h"
#include "UI/FSDSTheme.h"

#include "UI/SFSDSTrackMap.h"
#include "UI/SFSDSLogsPage.h"
#include "UI/SFSDSJobsPage.h"
#include "UI/SFSDSReleasesPage.h"
#include "UI/SFSDSReportsPage.h"
#include "UI/SFSDSWebPage.h"
#include "UI/SFSDSRunnersPage.h"
#include "UI/FSDSWidgets.h"
#include "UI/FSDSGraphics.h"
#include "UI/FSDSHud.h"
#include "UI/FSDSPipelineView.h"
#include "UI/FSDSStackStarter.h"
#include "UI/FSDSMissionControlClient.h"
#include "UI/FSDSRunnerSetup.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "HAL/PlatformProcess.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UI/FSDSUpdater.h"

#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SMenuAnchor.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSeparator.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/Layout/SUniformGridPanel.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "FSDSMenu"

// Always qualified (MenuUi::...): other UI files in the same unity blob
// bring their own Font / Accent into scope.
namespace MenuUi
{
	// The Mission Control panel's palette, so the two read as one product.
	const FLinearColor Accent = FSDSTheme::Gold;
	const FLinearColor Ink = FSDSTheme::Ink;
	const FLinearColor Muted = FSDSTheme::Muted;
	const FLinearColor Good = FSDSTheme::Good;
	const FLinearColor Bad = FSDSTheme::Bad;
	const FLinearColor Ground = FSDSTheme::Ground;   // opaque: the 3D view shows only while driving
	const FLinearColor Card = FSDSTheme::Card;
	const FLinearColor PlainBtn = FSDSTheme::PlainBtn;
	const FLinearColor GoBtn = FSDSTheme::GoBtn;
	const FLinearColor SecondBtn = FSDSTheme::SecondBtn;
	const FLinearColor Off(0.f, 0.f, 0.f, 0.f);

	FSlateFontInfo MenuFont(int32 Size, const TCHAR* Weight = TEXT("Regular"))
	{
		return FSDSTheme::Font(Size, Weight);
	}

	const FSlateBrush* White()
	{
		return FCoreStyle::Get().GetBrush("WhiteBrush");
	}

	FString Seconds(float S)
	{
		return FString::Printf(TEXT("%.2f s"), S);
	}
}

void SFSDSMenu::Construct(const FArguments& InArgs)
{
	Screen = InArgs._Screen;
	Tracks = InArgs._Tracks;
	Venues = InArgs._Venues;
	Results = InArgs._Results;
	Last = InArgs._Last;
	Referee = InArgs._Referee;
	LauncherKey = InArgs._LauncherKey;
	OnDrive = InArgs._OnDrive;
	OnResume = InArgs._OnResume;
	OnRestart = InArgs._OnRestart;
	OnMainMenu = InArgs._OnMainMenu;
	OnQuit = InArgs._OnQuit;
	OnTestDrive = InArgs._OnTestDrive;
	OnTracksChanged = InArgs._OnTracksChanged;
	OnStartStack = InArgs._OnStartStack;
	OnRebuildPipeline = InArgs._OnRebuildPipeline;
	RebuildStatus = InArgs._RebuildStatus;
	IsRebuilding = InArgs._IsRebuilding;
	RebuildFailed = InArgs._RebuildFailed;
	Client = InArgs._Client;
	EditorState = InArgs._EditorState;
	if (InArgs._StartInEditor) Page = EPage::Editor;
	if (InArgs._StartInBags) Page = EPage::Bags;
	if (InArgs._StartInJobs) Page = EPage::Jobs;
	OnQueued = InArgs._OnQueued;
	OnReplay = InArgs._OnReplay;
	BagsNote = InArgs._BagsNote;
	bBagsNoteError = InArgs._BagsNoteError;
	bPipelineDriving = InArgs._PipelineDriving;

	// Start from the last run's choices, or the first track.
	if (Last.IsSet())
	{
		// Back from a drive: its page, not the first one.
		if (Page == EPage::Launch) Page = EPage::Drive;
		Event = Last->Event;
		bPractice = Last->bPractice;
		Laps = Last->Event == EFSDSEventType::Trackdrive && !Last->bPractice ? Last->Laps : Laps;
		bAutonomous = Last->bAutonomous;
		bRecordBag = Last->bRecordBag;
		Selected = Tracks.IndexOfByPredicate([this](const FFSDSMenuTrack& T) { return T.Name == Last->Track.Name; });
		Location = Last->Track.Venue;
	}

	ChildSlot
	[
		Screen == EScreen::Main ? BuildMain() : BuildRunBox()
	];

	// The box over an autonomous run starts from what the backend says.
	if (Screen == EScreen::Pause && Last.IsSet() && Last->bAutonomous && Client.IsValid())
	{
		TWeakPtr<SFSDSMenu> Weak = SharedThis(this);
		Client->Get(TEXT("/api/res/status"), [Weak](const FFSDSMcReply& R)
		{
			TSharedPtr<SFSDSMenu> M = Weak.Pin();
			const TSharedPtr<FJsonObject> O = R.Object();
			if (M && O.IsValid()) O->TryGetBoolField(TEXT("res_active"), M->bResActive);
		});
		Client->Get(TEXT("/api/sim/status"), [Weak](const FFSDSMcReply& R)
		{
			TSharedPtr<SFSDSMenu> M = Weak.Pin();
			const TSharedPtr<FJsonObject> O = R.Object();
			if (M && O.IsValid()) O->TryGetBoolField(TEXT("paused"), M->bSimPaused);
		});
	}

	if (Screen == EScreen::Main)
	{
		SetEvent(Event, bPractice);   // fills the list, keeps the last track if it fits
		// the top bar's benchweb sign-in, whichever page is open
		RegisterActiveTimer(1.f, FWidgetActiveTimerDelegate::CreateLambda([this](double, float)
		{
			if (BenchPage.IsValid()) BenchPage->PollSignInShown();
			return EActiveTimerReturnType::Continue;
		}));
	}
}

void SFSDSMenu::SetRepoPrompt(const FString& Text, TFunction<void(int32)> OnChoice)
{
	RepoPrompt = Text;
	OnRepoChoice = MoveTemp(OnChoice);
}

void SFSDSMenu::SetMessage(const FString& Msg, bool bError)
{
	Message = Msg;
	bMessageError = bError;
}

FReply SFSDSMenu::OnKeyDown(const FGeometry&, const FKeyEvent& KeyEvent)
{
	if (KeyEvent.GetKey() == EKeys::Escape)
	{
		if (Screen == EScreen::Pause)
		{
			OnResume.ExecuteIfBound();
		}
		else if (Screen == EScreen::Main && Page != EPage::Editor)
		{
			Page = EPage::Launch;
		}
		return FReply::Handled();
	}
	return FReply::Unhandled();
}

// ---------------------------------------------------------------------------
// Building blocks

TSharedRef<SWidget> SFSDSMenu::MakeHeading(const FText& Title)
{
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 16, 0, 6)
		[
			SNew(SSeparator).Thickness(1.f).ColorAndOpacity(FLinearColor(1, 1, 1, 0.08f))
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
		[
			SNew(STextBlock).Text(Title).Font(MenuUi::MenuFont(10, TEXT("Mono"))).ColorAndOpacity(MenuUi::Accent)
		];
}

void SFSDSMenu::Go(EPage InPage)
{
	Page = InPage;
	// The code may have been fetched since Settings was built.
	if (InPage == EPage::Settings) RepoShown = FFSDSStackStarter::FindComposeDir();
#if PLATFORM_WINDOWS
	if (InPage == EPage::Settings) FFSDSRunnerSetup::Get().Refresh(Client);
#endif
	// Tracks may have come or gone outside the menu (Mission Control,
	// envgen, a file manager): read the folders again.
	if (InPage == EPage::Drive || InPage == EPage::Editor) OnTracksChanged.ExecuteIfBound();
}

bool SFSDSMenu::InGroup(EPage Tab) const
{
	switch (Tab)
	{
	case EPage::Launch: return Page == EPage::Launch || Page == EPage::Presets || Page == EPage::Drive || Page == EPage::Editor;
	case EPage::Jobs:   return Page == EPage::Jobs || Page == EPage::Reports || Page == EPage::Season || Page == EPage::Compare || Page == EPage::Bags || Page == EPage::Logs;
	default:            return Page == Tab;
	}
}

TSharedRef<SWidget> SFSDSMenu::NavTab(const FText& Label, EPage InPage, bool bSub)
{
	return FSDSUi::Tab(Label, [this, InPage, bSub]() { return bSub ? Page == InPage : InGroup(InPage); },
		[this, InPage]()
		{
			Go(InPage);
			if (InPage == EPage::Jobs && JobsPage.IsValid()) JobsPage->ShowList();
		}, bSub ? 11 : 13);
}

TSharedRef<SWidget> SFSDSMenu::GraphicsRow(const FText& Label, const TArray<FGraphicsChoice>& Choices)
{
	TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SBox).WidthOverride(230.f)
			[
				SNew(STextBlock).Text(Label).Font(MenuUi::MenuFont(11, TEXT("Bold"))).ColorAndOpacity(MenuUi::Ink)
			]
		];
	for (const FGraphicsChoice& C : Choices)
	{
		Row->AddSlot().AutoWidth().Padding(0, 0, 3, 0) [ MakeChoice(C.Label, C.IsOn, C.OnPick) ];
	}
	return Row;
}

TSharedRef<SWidget> SFSDSMenu::SpeedChoice(const FText& Label, double Speed)
{
	return MakeChoice(Label,
		[Speed]() { return FMath::IsNearlyEqual(FFSDSRealTime::Get().SpeedFactor(), Speed, 1e-3); },
		[Speed]() { FFSDSRealTime::Get().SetSpeedFactor(Speed); });
}

TSharedRef<SWidget> SFSDSMenu::MakeChoice(TAttribute<FText> Label, TFunction<bool()> IsOn, TFunction<void()> OnPick)
{
	return FSDSUi::Choice(Label, MoveTemp(IsOn), MoveTemp(OnPick));
}

TSharedRef<SWidget> SFSDSMenu::MakeBigButton(const FText& Label, FLinearColor Color, FSimpleDelegate OnClick,
	TAttribute<bool> Enabled)
{
	return SNew(SButton)
		.IsFocusable(false)
		.ButtonStyle(&FSDSTheme::FlatButton())
		.ButtonColorAndOpacity(Color)
		.ContentPadding(FMargin(16.f, 10.f))
		.HAlign(HAlign_Center)
		.IsEnabled(Enabled)
		.OnClicked_Lambda([OnClick]()
		{
			OnClick.ExecuteIfBound();
			return FReply::Handled();
		})
		[
			SNew(STextBlock).Text(Label).Font(MenuUi::MenuFont(13, TEXT("Bold"))).ColorAndOpacity(FLinearColor::White)
		];
}

// ---------------------------------------------------------------------------
// The front end

TSharedRef<SWidget> SFSDSMenu::BuildTopBar()
{
	auto Link = [](const TAttribute<FText>& Label, TFunction<void()> OnClick)
	{
		return FSDSUi::LinkButton(Label, MoveTemp(OnClick), 11, false);
	};
	// the signed-in name opens what can be done with it
	const TSharedRef<SMenuAnchor> NameAnchor = SNew(SMenuAnchor)
		.Placement(MenuPlacement_BelowRightAnchor)
		.OnGetMenuContent_Lambda([this]() -> TSharedRef<SWidget>
		{
			return SNew(SBorder).BorderImage(MenuUi::White()).BorderBackgroundColor(FSDSTheme::Green).Padding(FMargin(16.f, 10.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
				[
					FSDSUi::LinkButton(LOCTEXT("NameSignOut", "Sign out"),
						[this]() { FSlateApplication::Get().DismissAllMenus(); if (BenchPage.IsValid()) BenchPage->SignOut(); }, 11, false)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
				[
					FSDSUi::LinkButton(LOCTEXT("NameAccess", "Who can do what"),
						[this]() { FSlateApplication::Get().DismissAllMenus(); Go(EPage::Access); }, 11, false)
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					FSDSUi::LinkButton(LOCTEXT("NameSettings", "Account and runner settings"),
						[this]() { FSlateApplication::Get().DismissAllMenus(); SettingsTab = 1; Go(EPage::Settings); }, 11, false)
				]
			];
		});
	const TWeakPtr<SMenuAnchor> WeakName = NameAnchor;
	NameAnchor->SetContent(
					Link(TAttribute<FText>::CreateLambda([this]()
			{
				if (BenchPage.IsValid() && !BenchPage->BenchwebLogin().IsEmpty()) return FText::FromString(BenchPage->BenchwebLogin());
				if (BenchPage.IsValid() && !BenchPage->SignInCode().IsEmpty())
					return FText::Format(LOCTEXT("SignInType", "Type {0} on GitHub"), FText::FromString(BenchPage->SignInCode()));
				if (BenchPage.IsValid() && BenchPage->IsSignInWaiting()) return LOCTEXT("SignInWaiting", "Starting the backend...");
				if (BenchPage.IsValid() && !BenchPage->SignInError().IsEmpty()) return LOCTEXT("SignInRetry", "Sign-in failed: retry");
				return LOCTEXT("SignIn", "Sign in with GitHub");
			}), [this, WeakName]()
			{
				if (!BenchPage.IsValid()) return;
				if (!BenchPage->BenchwebLogin().IsEmpty())
				{
					if (const TSharedPtr<SMenuAnchor> M = WeakName.Pin()) M->SetIsOpen(!M->IsOpen(), true);
					return;
				}
				BenchPage->SignInNow();
			}));
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SBorder).BorderImage(MenuUi::White()).BorderBackgroundColor(FSDSTheme::Green).Padding(FMargin(24.f, 10.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 28, 0)
				[
					SNew(STextBlock).Text(LOCTEXT("Title", "IFSSIM")).Font(MenuUi::MenuFont(19, TEXT("Title"))).ColorAndOpacity(FLinearColor::White)
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 22, 0) [ NavTab(LOCTEXT("NavLaunch", "Launch"), EPage::Launch) ]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 22, 0) [ NavTab(LOCTEXT("NavJobs", "Jobs"), EPage::Jobs) ]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 22, 0) [ NavTab(LOCTEXT("NavRunners", "Runners"), EPage::Runners) ]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 22, 0) [ NavTab(LOCTEXT("NavReleases", "Releases"), EPage::Releases) ]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center) [ NavTab(LOCTEXT("NavSettings", "Settings"), EPage::Settings) ]
				+ SHorizontalBox::Slot().FillWidth(1.f) [ SNew(SSpacer) ]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 20, 0)
				[
					SNew(SBox).Visibility_Lambda([]() { return FFSDSUpdater::Get().HasUpdate() ? EVisibility::Visible : EVisibility::Collapsed; })
					[ Link(LOCTEXT("UpdateBadge", "A new build is out"), [this]() { Go(EPage::Releases); }) ]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 20, 0)
				[
					SNew(SBox).Visibility_Lambda([this]() { return BenchPage.IsValid() && !BenchPage->BenchwebUrl().IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed; })
					[ Link(LOCTEXT("OpenBw", "Open the benchweb"), [this]()
						{
							if (BenchPage.IsValid()) FPlatformProcess::LaunchURL(*BenchPage->BenchwebUrl(), nullptr, nullptr);
						}) ]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 20, 0)
				[
					NameAnchor
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					Link(LOCTEXT("Quit", "Quit"), [this]() { OnQuit.ExecuteIfBound(); })
				]
			]
		]
		// the strip under the bar, as the benchweb's
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SBox).HeightOverride(5.f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(0.885f) [ SNew(SBorder).BorderImage(MenuUi::White()).BorderBackgroundColor(FSDSTheme::GreenDeep) ]
				+ SHorizontalBox::Slot().FillWidth(0.115f) [ SNew(SBorder).BorderImage(MenuUi::White()).BorderBackgroundColor(FSDSTheme::Gold) ]
			]
		];
}

/** Whether another copy of the sim was running when this one first asked. */
static bool AnotherSimIsRunning()
{
	static FSystemWideCriticalSection Only(TEXT("IFSSIM-sim"), FTimespan::Zero());
	return !Only.IsValid();
}

TSharedRef<SWidget> SFSDSMenu::BuildBanner()
{
	// While a team job has the PC, or something needs saying about it.
	auto Text = [this]()
	{
		if (!Notice.IsEmpty() && FPlatformTime::Seconds() < NoticeUntil) return Notice;
		const FFSDSRunnerLink::FJob* J = FFSDSRunnerLink::Get().Using();
		if (J) return FString::Printf(TEXT("A team job is using this PC: %s. Browse, read results, draw tracks and queue as usual; driving waits."),
			*FFSDSRunnerLink::Describe(*J));
		return AnotherSimIsRunning() ? FString(TEXT("Another copy of the sim is running: they share the pipeline and its ports. Close one."))
			: FString();
	};
	return SNew(SBorder).BorderImage(MenuUi::White()).BorderBackgroundColor(FSDSTheme::Card).Padding(FMargin(28.f, 6.f))
		.Visibility_Lambda([Text]() { return Text().IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(STextBlock).Text_Lambda([Text]() { return FText::FromString(Text()); })
				.Font(MenuUi::MenuFont(11, TEXT("Bold"))).ColorAndOpacity(FSDSTheme::Gold).AutoWrapText(true)
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12, 0, 0, 0)
			[
				SNew(SBox).Visibility_Lambda([]() { return FFSDSRunnerLink::Get().Using() ? EVisibility::Visible : EVisibility::Collapsed; })
				[
					FSDSUi::Button(LOCTEXT("Watch", "Watch it (Esc comes back)"), FSDSUi::EKind::Plain, [this]() { OnResume.ExecuteIfBound(); })
				]
			]
		];
}

TSharedRef<SWidget> SFSDSMenu::BuildMain()
{
	// Launch and Jobs hold several pages: their own row of tabs.
	auto SubRow = [this](EPage Group, std::initializer_list<TPair<FText, EPage>> Pages)
	{
		TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox)
			.Visibility_Lambda([this, Group]() { return InGroup(Group) ? EVisibility::Visible : EVisibility::Collapsed; });
		for (const TPair<FText, EPage>& P : Pages)
		{
			Row->AddSlot().AutoWidth().Padding(0, 0, 20, 10) [ NavTab(P.Key, P.Value, /*bSub=*/true) ];
		}
		return Row;
	};

	TSharedRef<SWidget> Launch = SAssignNew(BenchPage, SFSDSBenchPage)
		.IsActive_Lambda([this]() { return Screen == EScreen::Main && Page == EPage::Launch; })
		.Client(Client)
		.OnDrivePage_Lambda([this]() { Go(EPage::Drive); })
		.OnQueued(OnQueued)
		.OnLaunched_Lambda([this]()
		{
			if (JobsPage.IsValid()) JobsPage->ShowList();
			Go(EPage::Jobs);
		});

	return SNew(SBorder).BorderImage(MenuUi::White()).BorderBackgroundColor(MenuUi::Ground).Padding(0.f)
	[
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight() [ BuildTopBar() ]
		+ SVerticalBox::Slot().AutoHeight() [ BuildBanner() ]
		+ SVerticalBox::Slot().AutoHeight().Padding(28, 14, 28, 0)
		[
			SubRow(EPage::Launch, { { LOCTEXT("SubLaunch", "Launch"), EPage::Launch }, { LOCTEXT("SubPresets", "Presets"), EPage::Presets },
				{ LOCTEXT("SubDrive", "Drive"), EPage::Drive },
				{ LOCTEXT("SubEditor", "Draw a track"), EPage::Editor } })
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(28, 0)
		[
			SubRow(EPage::Jobs, { { LOCTEXT("SubJobs", "Jobs"), EPage::Jobs }, { LOCTEXT("SubReports", "Reports"), EPage::Reports },
				{ LOCTEXT("SubSeason", "Season"), EPage::Season }, { LOCTEXT("SubCompare", "Compare"), EPage::Compare },
				{ LOCTEXT("SubBags", "Drives and bags"), EPage::Bags },
				{ LOCTEXT("SubLogs", "Stack logs"), EPage::Logs } })
		]
		+ SVerticalBox::Slot().FillHeight(1.f).Padding(28, 6, 28, 20)
		[
			// in EPage's order
			SNew(SWidgetSwitcher)
			.WidgetIndex_Lambda([this]() { return static_cast<int32>(Page); })
			+ SWidgetSwitcher::Slot() [ Launch ]
			+ SWidgetSwitcher::Slot() [ BuildDrivePage() ]
			+ SWidgetSwitcher::Slot()
			[
				SAssignNew(EditorPage, SFSDSTrackEditor)
				.State(EditorState)
				.Client(Client)
				.Tracks(Tracks)
				.Venues(Venues)
				.OnTestDrive(OnTestDrive)
				.OnSaved(OnTracksChanged)
				.OnStartStack(OnStartStack)
			]
			+ SWidgetSwitcher::Slot()
			[
				SAssignNew(JobsPage, SFSDSJobsPage)
				.IsActive_Lambda([this]() { return Screen == EScreen::Main && Page == EPage::Jobs; })
				.Client(Client)
				.OnNewRun_Lambda([this]() { Go(EPage::Launch); })
				.OnLaunchAgain_Lambda([this](TSharedPtr<FJsonObject> Spec)
				{
					FString Name;
					if (Spec.IsValid()) Spec->TryGetStringField(TEXT("name"), Name);
					if (BenchPage.IsValid()) BenchPage->AddSpec(Spec, Name.IsEmpty() ? FString(TEXT("Again")) : Name);
					Go(EPage::Launch);
				})
			]
			+ SWidgetSwitcher::Slot() [ BuildBagsPage() ]
			+ SWidgetSwitcher::Slot()
			[
				SNew(SFSDSLogsPage)
				.IsActive_Lambda([this]() { return Screen == EScreen::Main && Page == EPage::Logs; })
			]
			+ SWidgetSwitcher::Slot()
			[
				SNew(SFSDSReleasesPage)
				.Client(Client)
				.IsActive_Lambda([this]() { return Screen == EScreen::Main && Page == EPage::Releases; })
			]
			+ SWidgetSwitcher::Slot() [ BuildSettingsPage() ]
			+ SWidgetSwitcher::Slot()
			[
				SNew(SFSDSRunnersPage)
				.Client(Client)
				.IsActive_Lambda([this]() { return Screen == EScreen::Main && Page == EPage::Runners; })
				.OnThisPc_Lambda([this]() { SettingsTab = 1; Go(EPage::Settings); })
			]
			+ SWidgetSwitcher::Slot()
			[
				SNew(SFSDSReportsPage)
				.Client(Client)
				.IsActive_Lambda([this]() { return Screen == EScreen::Main && Page == EPage::Reports; })
			]
			+ SWidgetSwitcher::Slot()
			[
				SNew(SFSDSWebPage)
				.Kind(SFSDSWebPage::EKind::Presets)
				.Client(Client)
				.Bench(BenchPage)
				.OnLaunchPage_Lambda([this]() { Go(EPage::Launch); })
				.IsActive_Lambda([this]() { return Screen == EScreen::Main && Page == EPage::Presets; })
			]
			+ SWidgetSwitcher::Slot()
			[
				SNew(SFSDSWebPage)
				.Kind(SFSDSWebPage::EKind::Season)
				.Client(Client)
				.Bench(BenchPage)
				.OnLaunchPage_Lambda([this]() { Go(EPage::Launch); })
				.IsActive_Lambda([this]() { return Screen == EScreen::Main && Page == EPage::Season; })
			]
			+ SWidgetSwitcher::Slot()
			[
				SNew(SFSDSWebPage)
				.Kind(SFSDSWebPage::EKind::Compare)
				.Client(Client)
				.Bench(BenchPage)
				.OnLaunchPage_Lambda([this]() { Go(EPage::Launch); })
				.IsActive_Lambda([this]() { return Screen == EScreen::Main && Page == EPage::Compare; })
			]
			+ SWidgetSwitcher::Slot()
			[
				SNew(SFSDSWebPage)
				.Kind(SFSDSWebPage::EKind::Access)
				.Client(Client)
				.Bench(BenchPage)
				.OnLaunchPage_Lambda([this]() { Go(EPage::Launch); })
				.IsActive_Lambda([this]() { return Screen == EScreen::Main && Page == EPage::Access; })
			]
		]
	];
}

TSharedRef<SWidget> SFSDSMenu::BuildDrivePage()
{
	auto EventChoice = [this](const FText& Label, EFSDSEventType E, bool bP)
	{
		return MakeChoice(Label,
			[this, E, bP]() { return bPractice == bP && (bP || Event == E); },
			[this, E, bP]() { SetEvent(E, bP); });
	};

	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth()
		[
			SNew(SBox).WidthOverride(400.f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock).Text(LOCTEXT("DriveTitle", "Drive"))
					.Font(MenuUi::MenuFont(20, TEXT("Title"))).ColorAndOpacity(MenuUi::Ink)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(3, 4, 3, 0)
				[
					SNew(STextBlock).Text(LOCTEXT("DriveAbout", "Drive now, yourself or by watching the pipeline. Results are not kept: for a test with results, use Launch."))
					.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
				]
				// Where: a venue and its tracks, or anywhere (every track). Only
				// with venues to pick from.
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SVerticalBox)
					.Visibility_Lambda([this]() { return Venues.Num() > 0 ? EVisibility::Visible : EVisibility::Collapsed; })
					+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Location", "LOCATION")) ]
					+ SVerticalBox::Slot().AutoHeight().Padding(3, 0)
					[
						SAssignNew(LocationPicker, SFSDSLocationPicker)
						.NoneLabel(LOCTEXT("Anywhere", "Anywhere"))
						.Venues(Venues)
						.Selected_Lambda([this]() { return Location; })
						.CountOf([this](const FString& V) { return CountAt(V); })
						.OnPicked_Lambda([this](const FString& V) { SetLocation(V); })
					]
				]
				+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Event", "EVENT")) ]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SUniformGridPanel).SlotPadding(FMargin(3.f))
					+ SUniformGridPanel::Slot(0, 0) [ EventChoice(LOCTEXT("EvAccel", "Acceleration"), EFSDSEventType::Acceleration, false) ]
					+ SUniformGridPanel::Slot(1, 0) [ EventChoice(LOCTEXT("EvSkid", "Skidpad"), EFSDSEventType::Skidpad, false) ]
					+ SUniformGridPanel::Slot(2, 0) [ EventChoice(LOCTEXT("EvAuto", "Autocross"), EFSDSEventType::Autocross, false) ]
					+ SUniformGridPanel::Slot(0, 1) [ EventChoice(LOCTEXT("EvTrack", "Trackdrive"), EFSDSEventType::Trackdrive, false) ]
					+ SUniformGridPanel::Slot(1, 1) [ EventChoice(LOCTEXT("EvPractice", "Practice"), EFSDSEventType::Trackdrive, true) ]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(3, 6, 3, 0)
				[
					SNew(STextBlock)
					.Text_Lambda([this]() { return EventHint(); })
					.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
				]
				// Laps, Trackdrive only.
				+ SVerticalBox::Slot().AutoHeight().Padding(3, 6, 3, 0)
				[
					SNew(SHorizontalBox)
					.Visibility_Lambda([this]() { return Event == EFSDSEventType::Trackdrive && !bPractice ? EVisibility::Visible : EVisibility::Collapsed; })
					+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
					[
						SNew(STextBlock).Text(LOCTEXT("Laps", "Laps")).Font(MenuUi::MenuFont(11)).ColorAndOpacity(MenuUi::Muted)
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						MakeChoice(LOCTEXT("LapsDown", "-"), []() { return false; }, [this]() { Laps = FMath::Max(1, Laps - 1); })
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12, 0)
					[
						SNew(SBox).WidthOverride(24.f).HAlign(HAlign_Center)
						[
							SNew(STextBlock).Text_Lambda([this]() { return FText::AsNumber(Laps); })
							.Font(MenuUi::MenuFont(13, TEXT("Bold"))).ColorAndOpacity(MenuUi::Ink)
						]
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						MakeChoice(LOCTEXT("LapsUp", "+"), []() { return false; }, [this]() { Laps = FMath::Min(30, Laps + 1); })
					]
				]
				+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Track", "TRACK")) ]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
				[
					SNew(SEditableTextBox)
					.Visibility_Lambda([this]() { return Tracks.Num() > 12 || !Search.IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed; })
					.Font(MenuUi::MenuFont(11))
					.HintText(LOCTEXT("SearchHint", "search tracks"))
					.Text_Lambda([this]() { return FText::FromString(Search); })
					.OnTextChanged_Lambda([this](const FText& T)
					{
						Search = T.ToString().TrimStartAndEnd();
						SetEvent(Event, bPractice);
					})
				]
				+ SVerticalBox::Slot().FillHeight(1.f)
				[
					SAssignNew(DriveList, SScrollBox)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
				[
					SNew(SHorizontalBox)
					.Visibility_Lambda([this]() { return Client.IsValid() ? EVisibility::Visible : EVisibility::Collapsed; })
					+ SHorizontalBox::Slot().FillWidth(1.f).Padding(3.f).VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Text(LOCTEXT("NewTracksHint", "New tracks, drawn or random: Draw a track."))
						.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
					]
					+ SHorizontalBox::Slot().FillWidth(1.f).Padding(3.f).VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Visibility_Lambda([this]()
						{
							return Tracks.IsValidIndex(Selected) && !WhyKept(Tracks[Selected].Name).IsEmpty()
								? EVisibility::Visible : EVisibility::Collapsed;
						})
						.Text_Lambda([this]()
						{
							return Tracks.IsValidIndex(Selected) ? FText::FromString(WhyKept(Tracks[Selected].Name)) : FText::GetEmpty();
						})
						.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
					]
					+ SHorizontalBox::Slot().FillWidth(1.f).Padding(3.f)
					[
						SNew(SBox)
						.Visibility_Lambda([this]()
						{
							return Tracks.IsValidIndex(Selected) && WhyKept(Tracks[Selected].Name).IsEmpty()
								? EVisibility::Visible : EVisibility::Collapsed;
						})
						[
							MakeChoice(TAttribute<FText>::CreateLambda([this]()
								{
									const bool bArmed = FPlatformTime::Seconds() < DeleteArmedUntil
										&& Tracks.IsValidIndex(Selected) && DeleteArmedFor == Tracks[Selected].Name;
									return bArmed ? LOCTEXT("DeleteSure", "Click again to delete") : LOCTEXT("Delete", "Delete this track");
								}),
								[]() { return false; }, [this]() { DeleteTrack(); })
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Driver", "DRIVER")) ]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.f).Padding(3.f)
					[
						MakeChoice(LOCTEXT("Manual", "Manual (keyboard)"),
							[this]() { return !bAutonomous; }, [this]() { bAutonomous = false; })
					]
					// Practice is manual: Mission Control has no practice mission.
					+ SHorizontalBox::Slot().FillWidth(1.f).Padding(3.f)
					[
						SNew(SBox)
						.Visibility_Lambda([this]() { return bPractice ? EVisibility::Collapsed : EVisibility::Visible; })
						[
							MakeChoice(LOCTEXT("Autonomous", "Autonomous"),
								[this]() { return bAutonomous; },
								[this]()
								{
									// Switching to the pipeline starts at real time; slow
									// motion is a choice made after.
									if (!bAutonomous) FFSDSRealTime::Get().SetSpeedFactor(1.0);
									bAutonomous = true;
								})
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(3, 6, 3, 0)
				[
					SNew(STextBlock)
					.Text_Lambda([this]()
					{
						return bAutonomous
							? FText::Format(LOCTEXT("AutoHint",
								"The DV pipeline drives. Start loads the track and starts the session through "
								"Mission Control's backend, starting the Docker stack first if it isn't running. Esc during the run: stop "
								"it or start again. ({0} opens the engineers' panel.)"), LauncherKey)
							: bPractice ? LOCTEXT("ManualHintPractice", "You drive with the keyboard or a gamepad. Esc pauses. "
								"Practice is for you; for the pipeline, pick an event.")
							: LOCTEXT("ManualHint", "You drive with the keyboard or a gamepad. Esc pauses.");
					})
					.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(3, 14, 3, 0)
				[
					MakeBigButton(LOCTEXT("Start", "Start"), MenuUi::GoBtn,
						FSimpleDelegate::CreateLambda([this]()
						{
							if (!Tracks.IsValidIndex(Selected)) return;
							FFSDSDriveRequest R;
							R.Track = Tracks[Selected];
							R.Event = Event;
							R.bPractice = bPractice;
							R.Laps = Event == EFSDSEventType::Trackdrive && !bPractice ? Laps : 1;
							R.bAutonomous = bAutonomous;
							R.bRecordBag = bAutonomous && bRecordBag;
							R.Reference = bAutonomous && !Reference().IsEmpty() ? FCString::Atod(*Reference()) : 0.0;
							OnDrive.ExecuteIfBound(R);
						}),
						TAttribute<bool>::CreateLambda([this]() { return Tracks.IsValidIndex(Selected); }))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(3, 8, 3, 0)
				[
					SNew(STextBlock)
					.Text_Lambda([this]() { return FText::FromString(Message); })
					.Visibility_Lambda([this]() { return Message.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
					.ColorAndOpacity_Lambda([this]() { return FSlateColor(bMessageError ? MenuUi::Bad : MenuUi::Good); })
					.Font(MenuUi::MenuFont(10)).AutoWrapText(true)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(3, 8, 3, 0)
				[
					SNew(SVerticalBox)
					.Visibility_Lambda([this]() { return RepoPrompt.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock)
						.Text_Lambda([this]() { return FText::FromString(RepoPrompt); })
						.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Ink).AutoWrapText(true)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
					[
						SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(3.f, 3.f))
						+ SWrapBox::Slot() [ MakeChoice(LOCTEXT("RepoGet", "Get it"), []() { return false; },
							[this]() { if (OnRepoChoice) OnRepoChoice(0); }) ]
						+ SWrapBox::Slot() [ MakeChoice(LOCTEXT("RepoElsewhere", "Somewhere else..."), []() { return false; },
							[this]() { if (OnRepoChoice) OnRepoChoice(1); }) ]
						+ SWrapBox::Slot() [ MakeChoice(LOCTEXT("RepoHave", "I have it..."), []() { return false; },
							[this]() { if (OnRepoChoice) OnRepoChoice(2); }) ]
						+ SWrapBox::Slot() [ MakeChoice(LOCTEXT("RepoNotNow", "Not now"), []() { return false; },
							[this]() { if (OnRepoChoice) OnRepoChoice(3); }) ]
					]
				]
			]
		]
		+ SHorizontalBox::Slot().FillWidth(1.f).Padding(28, 0, 0, 0)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().FillHeight(1.f)
			[
				SAssignNew(DriveMap, SFSDSTrackMap)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 8, 0, 0)
			[
				SNew(STextBlock)
				.Text_Lambda([this]() { return TrackSummary(Selected); })
				.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted)
			]
			// How the pipeline's run goes: under the map, where there is room.
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
			[
				SNew(SHorizontalBox)
				.Visibility_Lambda([this]() { return bAutonomous ? EVisibility::Visible : EVisibility::Collapsed; })
				+ SHorizontalBox::Slot().FillWidth(1.6f).Padding(0, 0, 18, 0)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Timing", "TIMING")) ]
					+ SVerticalBox::Slot().AutoHeight()
					[
						// "Real time" needs more room than the slow motions.
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.7f).Padding(3.f) [ SpeedChoice(LOCTEXT("RealTime", "Real time"), 1.0) ]
						+ SHorizontalBox::Slot().FillWidth(1.f).Padding(3.f) [ SpeedChoice(LOCTEXT("Slow50", "0.5x"), 0.5) ]
						+ SHorizontalBox::Slot().FillWidth(1.f).Padding(3.f) [ SpeedChoice(LOCTEXT("Slow25", "0.25x"), 0.25) ]
						+ SHorizontalBox::Slot().FillWidth(1.f).Padding(3.f) [ SpeedChoice(LOCTEXT("Slow10", "0.1x"), 0.1) ]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(3, 6, 3, 0)
					[
						SNew(STextBlock)
						.Text_Lambda([]()
						{
							const double S = FFSDSRealTime::Get().SpeedFactor();
							return S >= 1.0
								? LOCTEXT("RealTimeHint", "For the car's computer: the sim keeps pace with the real "
									"world, as on track. The HUD warns if this PC can't keep up.")
								: FText::Format(LOCTEXT("SlowHint", "For comparing algorithms: the sim runs at {0} of real "
									"time, so the pipeline gets {1}x its real time per step. Physics and sensors are "
									"unchanged; the view is choppier."),
									FText::FromString(FString::Printf(TEXT("%gx"), S)), FText::AsNumber(FMath::RoundToInt(1.0 / S)));
						})
						.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
					]
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0, 0, 18, 0)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Recording", "RECORDING")) ]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.f).Padding(3.f)
						[
							MakeChoice(LOCTEXT("NoBag", "No bag"), [this]() { return !bRecordBag; }, [this]() { bRecordBag = false; })
						]
						+ SHorizontalBox::Slot().FillWidth(1.f).Padding(3.f)
						[
							MakeChoice(LOCTEXT("Bag", "Record a bag"), [this]() { return bRecordBag; }, [this]() { bRecordBag = true; })
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(3, 6, 3, 0)
					[
						SNew(STextBlock)
						.Text(LOCTEXT("BagHint", "A rosbag of the run's topics, for replaying it, in the bags folder of the "
							"team's code (tools/list-bags.sh). Heavy: it records every LiDAR scan (about 15 MB a second), "
							"so a busy PC can slow the pipeline down, and saving it after the run can take a few minutes."))
						.Visibility_Lambda([this]() { return bRecordBag ? EVisibility::Visible : EVisibility::Collapsed; })
						.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
					]
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0, 0, 0, 0)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Scoring", "SCORING")) ]
					+ SVerticalBox::Slot().AutoHeight().Padding(3.f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 8, 0)
						[
							SNew(STextBlock).Text(LOCTEXT("RefLabel", "Reference time"))
							.Font(MenuUi::MenuFont(11)).ColorAndOpacity(MenuUi::Muted)
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
						[
							SNew(SBox).WidthOverride(110.f)
							[
								SNew(SEditableTextBox)
								.Font(MenuUi::MenuFont(11))
								.HintText(LOCTEXT("RefHint", "none"))
								.Text_Lambda([this]() { return FText::FromString(Reference()); })
								.OnTextCommitted_Lambda([this](const FText& Text, ETextCommit::Type)
								{
									FString In = Text.ToString().TrimStartAndEnd().Replace(TEXT(","), TEXT("."));
									In.RemoveFromEnd(TEXT("s"));
									In.TrimEndInline();
									if (In.IsEmpty() || (In.IsNumeric() && FCString::Atod(*In) > 0.0))
									{
										SetReference(In);
										Message.Reset();
									}
									else
									{
										SetMessage(TEXT("The reference time is a number of seconds, like 62.5, or empty for none."), true);
									}
								})
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(6, 0, 0, 0)
						[
							SNew(STextBlock).Text(LOCTEXT("RefUnit", "s")).Font(MenuUi::MenuFont(11)).ColorAndOpacity(MenuUi::Muted)
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(3, 4, 3, 0)
					[
						SNew(STextBlock)
						.Text_Lambda([this]()
						{
							return Reference().IsEmpty()
								? LOCTEXT("RefNoneHint", "The fastest corrected time for this event on this track, the one FS "
									"scores against. Without it the run gets its time and penalties but no points.")
								: LOCTEXT("RefSetHint", "Points are scored against this time, as at FS. Saved for this event "
									"and track.");
						})
						.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
					]
				]
			]
		];
}

TSharedRef<SWidget> SFSDSMenu::BuildBagsPage()
{
	TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
	const int32 N = Results.IsValid() ? Results->Num() : 0;
	for (int32 i = N - 1; i >= 0; --i)
	{
		const FFSDSRunResult& R = (*Results)[i];
		float Best = 0.f, Total = 0.f;
		for (float L : R.Laps)
		{
			Total += L;
			Best = Best > 0.f ? FMath::Min(Best, L) : L;
		}
		const FString Head = FString::Printf(TEXT("%s   %s  ·  %s"),
			*R.When.ToString(TEXT("%H:%M")), *R.Track,
			*(FFSDSMenu::EventName(R.Event, R.bPractice) + (R.bAutonomous ? TEXT(", autonomous") : TEXT(""))));
		FString Body = R.bPractice ? FString::Printf(TEXT("Laps %d"), R.Laps.Num())
			: FString::Printf(TEXT("Laps %d/%d"), R.Laps.Num(), R.RequiredLaps);
		if (R.Laps.Num() > 0)
		{
			Body += FString::Printf(TEXT("   best %s   total %s"), *MenuUi::Seconds(Best), *MenuUi::Seconds(Total));
		}
		Body += FString::Printf(TEXT("   cones down %d   off course %d"), R.ConesDown, R.OffCourse);
		if (R.bScored && R.bFinished) Body += TEXT("\n") + ScoreText(R);
		if (R.bBag) Body += TEXT("\nBag recorded: it shows in Drives and bags once it is copied out (a few minutes).");

		List->AddSlot().AutoHeight().Padding(0, 0, 0, 10)
		[
			SNew(SBorder)
			.BorderImage(MenuUi::White())
			.BorderBackgroundColor(MenuUi::Card)
			.Padding(FMargin(12.f, 8.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.f)
					[
						SNew(STextBlock).Text(FText::FromString(Head)).Font(MenuUi::MenuFont(11, TEXT("Bold"))).ColorAndOpacity(MenuUi::Ink)
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(STextBlock)
						.Text(R.bFinished ? LOCTEXT("Finished", "finished") : R.bPractice ? FText::GetEmpty() : LOCTEXT("NotFinished", "not finished"))
						.Font(MenuUi::MenuFont(10, TEXT("Bold")))
						.ColorAndOpacity(R.bFinished ? MenuUi::Good : MenuUi::Muted)
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
				[
					SNew(STextBlock).Text(FText::FromString(Body)).Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted)
				]
			]
		];
	}
	if (N == 0)
	{
		List->AddSlot().AutoHeight()
		[
			SNew(STextBlock).Text(LOCTEXT("NoRuns", "No runs yet. Your manual runs show up here."))
			.Font(MenuUi::MenuFont(11)).ColorAndOpacity(MenuUi::Muted)
		];
	}

	TSharedRef<SWidget> Drives = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8) [ FSDSUi::Title(LOCTEXT("DrivesTitle", "Drives since the sim started")) ]
		+ SVerticalBox::Slot().FillHeight(1.f)
		[
			SNew(SScrollBox)
			+ SScrollBox::Slot() [ List ]
			+ SScrollBox::Slot() [ MakeHeading(LOCTEXT("SessionLog", "SESSION LOG")) ]
			+ SScrollBox::Slot()
			[
				SNew(SHorizontalBox)
				.Visibility_Lambda([this]() { return Client.IsValid() ? EVisibility::Visible : EVisibility::Collapsed; })
				+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
				[
					MakeChoice(LOCTEXT("ShowLog", "Show the session log"), [this]() { return bLogLoading; }, [this]() { FetchLog(); })
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
				[
					MakeChoice(LOCTEXT("SaveLog", "Save it to a file"), []() { return false; }, [this]() { SaveLog(); })
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(9, 0, 0, 0)
				[
					SNew(STextBlock).Text_Lambda([this]() { return FText::FromString(LogNote); })
					.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
				]
			]
			+ SScrollBox::Slot().Padding(0, 8, 0, 0)
			[
				SAssignNew(LogBox, SVerticalBox)
			]
		];

	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().FillHeight(1.f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0, 0, 24, 0) [ Drives ]
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SAssignNew(BagsPage, SFSDSBagsPage)
				.IsActive_Lambda([this]() { return Screen == EScreen::Main && Page == EPage::Bags; })
				.OnReplay(OnReplay)
				.Client(Client)
				.Note(BagsNote)
				.NoteError(bBagsNoteError)
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 8, 0, 0)
		[
			FSDSUi::Muted(LOCTEXT("BenchRecs", "A benchmark's recordings are on its job page. They have no point clouds and aren't replayed in the sim."))
		];
}

TSharedRef<SWidget> SFSDSMenu::BuildSettingsPage()
{
	RepoShown = FFSDSStackStarter::FindComposeDir();
	TSharedRef<SVerticalBox> Keys = SNew(SVerticalBox);
	auto Row = [&Keys](const FText& Key, const FText& What)
	{
		Keys->AddSlot().AutoHeight().Padding(0, 3)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox).WidthOverride(230.f)
				[
					SNew(STextBlock).Text(Key).Font(MenuUi::MenuFont(11, TEXT("Bold"))).ColorAndOpacity(MenuUi::Ink)
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(STextBlock).Text(What).Font(MenuUi::MenuFont(11)).ColorAndOpacity(MenuUi::Muted)
			]
		];
	};
	Row(LOCTEXT("KThrottle", "W  /  Up"), LOCTEXT("KThrottleW", "Throttle"));
	Row(LOCTEXT("KReverse", "S  /  Down"), LOCTEXT("KReverseW", "Reverse"));
	Row(LOCTEXT("KSteer", "A D  /  Left Right"), LOCTEXT("KSteerW", "Steer"));
	Row(LOCTEXT("KBrake", "Space"), LOCTEXT("KBrakeW", "Brake"));
	Row(LOCTEXT("KPause", "Esc"), LOCTEXT("KPauseW", "Pause the run"));
	Row(LauncherKey, LOCTEXT("KPanelW", "Mission Control panel (for engineers)"));
	Row(LOCTEXT("KPad", "Gamepad"), LOCTEXT("KPadW", "Right trigger throttle, left trigger brake, left stick steer"));

	TSharedRef<SVerticalBox> Left = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Performance", "PERFORMANCE")) ]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SBox).WidthOverride(230.f)
				[
					SNew(STextBlock).Text(LOCTEXT("MenuFps", "Menu frame rate"))
					.Font(MenuUi::MenuFont(11, TEXT("Bold"))).ColorAndOpacity(MenuUi::Ink)
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 3, 0)
			[
				MakeChoice(LOCTEXT("Fps60", "60"), []() { return FFSDSMenu::GetMenuFrameRate() == 60; }, []() { FFSDSMenu::SetMenuFrameRate(60); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 3, 0)
			[
				MakeChoice(LOCTEXT("Fps30", "30"), []() { return FFSDSMenu::GetMenuFrameRate() == 30; }, []() { FFSDSMenu::SetMenuFrameRate(30); })
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				MakeChoice(LOCTEXT("Fps15", "15"), []() { return FFSDSMenu::GetMenuFrameRate() == 15; }, []() { FFSDSMenu::SetMenuFrameRate(15); })
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(STextBlock)
			.Text(FText::Format(LOCTEXT("MenuFpsHint",
				"While this menu is up and nothing drives, the sim draws this many frames a second "
				"({0} when its window is minimised), so it costs less in the background. A run always "
				"goes at the sim's full rate: every frame is a fixed physics step, so fewer frames would "
				"slow the simulation down and give the pipeline more time than on the car. The HUD's "
				"\"Real time\" line shows how close a run is to real time."), FText::AsNumber(FFSDSMenu::MinimisedFrameRate)))
			.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
		]
		+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Hud", "HUD")) ]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SBox).WidthOverride(230.f)
				[
					SNew(STextBlock).Text(LOCTEXT("HudDetail", "What it shows"))
					.Font(MenuUi::MenuFont(11, TEXT("Bold"))).ColorAndOpacity(MenuUi::Ink)
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 3, 0)
			[
				MakeChoice(LOCTEXT("HudBasic", "Basic"), []() { return !FFSDSHud::IsDetailed(); }, []() { FFSDSHud::SetDetailed(false); })
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				MakeChoice(LOCTEXT("HudDetailed", "Detailed"), []() { return FFSDSHud::IsDetailed(); }, []() { FFSDSHud::SetDetailed(true); })
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(STextBlock)
			.Text(FText::Format(LOCTEXT("HudDetailHint",
				"Basic: speed, pedals, steering, laps and penalties. Detailed adds the motor's regen (torque, "
				"power and which cap binds) and the car's position and heading. {0} shows and hides the HUD."),
				FText::FromString(FFSDSHud::ToggleKey().GetDisplayName().ToString())))
			.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
		]
		+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Graphics", "GRAPHICS")) ]
		+ SVerticalBox::Slot().AutoHeight() [ GraphicsRow(LOCTEXT("GQuality", "Quality"),
			{ { LOCTEXT("GLow", "Low"), []() { return FFSDSGraphics::Get().GetSettings().Quality == FFSDSGraphics::EQuality::Low; },
				  []() { FFSDSGraphics::Get().SetQuality(FFSDSGraphics::EQuality::Low); } },
			  { LOCTEXT("GMedium", "Medium"), []() { return FFSDSGraphics::Get().GetSettings().Quality == FFSDSGraphics::EQuality::Medium; },
				  []() { FFSDSGraphics::Get().SetQuality(FFSDSGraphics::EQuality::Medium); } },
			  { LOCTEXT("GHigh", "High"), []() { return FFSDSGraphics::Get().GetSettings().Quality == FFSDSGraphics::EQuality::High; },
				  []() { FFSDSGraphics::Get().SetQuality(FFSDSGraphics::EQuality::High); } } }) ]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0) [ GraphicsRow(LOCTEXT("GRes", "Resolution"),
			{ { LOCTEXT("G25", "25%"), []() { return FFSDSGraphics::Get().GetSettings().ResolutionPct == 25; }, []() { FFSDSGraphics::Get().SetResolution(25); } },
			  { LOCTEXT("G50", "50%"), []() { return FFSDSGraphics::Get().GetSettings().ResolutionPct == 50; }, []() { FFSDSGraphics::Get().SetResolution(50); } },
			  { LOCTEXT("G75", "75%"), []() { return FFSDSGraphics::Get().GetSettings().ResolutionPct == 75; }, []() { FFSDSGraphics::Get().SetResolution(75); } },
			  { LOCTEXT("G100", "100%"), []() { return FFSDSGraphics::Get().GetSettings().ResolutionPct == 100; }, []() { FFSDSGraphics::Get().SetResolution(100); } } }) ]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0) [ GraphicsRow(LOCTEXT("GView", "View while the pipeline drives"),
			{ { LOCTEXT("GShown", "Shown"), []() { return !FFSDSGraphics::Get().GetSettings().bHideViewWhileAutonomous; },
				  []() { FFSDSGraphics::Get().SetHideViewWhileAutonomous(false); } },
			  { LOCTEXT("GHidden", "Hidden"), []() { return FFSDSGraphics::Get().GetSettings().bHideViewWhileAutonomous; },
				  []() { FFSDSGraphics::Get().SetHideViewWhileAutonomous(true); } } }) ]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 10, 0, 0)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox).IsEnabled_Lambda([]() { return !FFSDSRunnerLink::Get().Using(); })
				[
				MakeChoice(LOCTEXT("GFind", "Find the best for this PC"),
					[]() { return FFSDSGraphics::Get().IsRecommending(); },
					[this]()
					{
						RecommendResult.Reset();
						TWeakPtr<SFSDSMenu> Weak = SharedThis(this);
						FFSDSGraphics::Get().Recommend([Weak](const FString& Msg)
						{
							if (TSharedPtr<SFSDSMenu> M = Weak.Pin()) M->RecommendResult = Msg;
						});
					})
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(12, 0, 0, 0)
			[
				SNew(STextBlock)
				.Text_Lambda([this]()
				{
					const FFSDSGraphics& G = FFSDSGraphics::Get();
					return FText::FromString(G.IsRecommending() ? G.RecommendProgress() : RecommendResult);
				})
				.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Ink).AutoWrapText(true)
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(STextBlock)
			.Text(LOCTEXT("GraphicsHint",
				"These only change the view you watch: the LiDAR renders its own images of the scene, and its "
				"scans stay the same at every setting. Low at 25% is the cheapest. Hiding the view while the "
				"pipeline drives gives its GPU and CPU time back (the HUD and the Esc box still show). Find the "
				"best tries each setting for a few seconds and keeps the best looking one that leaves the GPU "
				"room within each 1/60 s frame."))
			.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
		]
		;

	TSharedRef<SVerticalBox> Right = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("PipelineCode", "PIPELINE CODE")) ]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				// the folder picker is Windows'
				SNew(SBox).Visibility(PLATFORM_WINDOWS ? EVisibility::Visible : EVisibility::Collapsed)
				[
				MakeChoice(LOCTEXT("RepoChange", "Change..."), []() { return false; }, [this]()
				{
					FString Picked;
					if (!FFSDSStackStarter::PickFolder(TEXT("The IFSSIM folder (with docker-compose.yml in it)"),
						RepoShown.IsEmpty() ? FFSDSStackStarter::SuggestedRepoDir() : RepoShown, Picked)) return;
					if (!FFSDSStackStarter::IsRepo(Picked))
					{
						RepoNote = FString::Printf(TEXT("%s has no docker-compose.yml: pick the IFSSIM folder itself."), *Picked);
						return;
					}
					FFSDSStackStarter::SaveRepoDir(Picked);
					RepoShown = FFSDSStackStarter::FindComposeDir();
					RepoNote = RepoShown == Picked ? FString()
						: TEXT("Saved, but settings.json's MissionControl.ComposeDir or IFSSIM_ROOT points elsewhere and wins.");
					OnTracksChanged.ExecuteIfBound();   // its tracks
				})
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(12, 0, 0, 0)
			[
				SNew(STextBlock)
				.Text_Lambda([this]()
				{
					if (RepoShown.IsEmpty()) return FText::FromString(TEXT("Not on this PC. ") + FFSDSStackStarter::NoCodeHint());
					FString Shown = RepoShown;
					FPaths::MakePlatformFilename(Shown);   // C:\Users\..., as Windows shows it
					return FText::FromString(Shown);
				})
				.Font(MenuUi::MenuFont(11)).ColorAndOpacity(MenuUi::Ink).AutoWrapText(true)
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(STextBlock)
			.Text_Lambda([this]()
			{
				return FText::FromString(RepoNote.IsEmpty()
					? FString(TEXT("The team's code (the IFSSIM repo): the pipeline and Mission Control's backend run from it in Docker, "
						"and Start with Autonomous starts them."))
					: RepoNote);
			})
			.Font(MenuUi::MenuFont(10)).ColorAndOpacity_Lambda([this]() { return FSlateColor(RepoNote.IsEmpty() ? MenuUi::Muted : MenuUi::Bad); })
			.AutoWrapText(true)
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 10, 0, 0)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				MakeChoice(LOCTEXT("Rebuild", "Rebuild pipeline"),
					[this]() { return IsRebuilding && IsRebuilding(); },
					[this]() { OnRebuildPipeline.ExecuteIfBound(); })
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(12, 0, 0, 0)
			[
				SNew(STextBlock)
				.Text_Lambda([this]() { return FText::FromString(RebuildStatus ? RebuildStatus() : FString()); })
				.ColorAndOpacity_Lambda([this]() { return FSlateColor(RebuildFailed && RebuildFailed() ? MenuUi::Bad : MenuUi::Good); })
				.Font(MenuUi::MenuFont(10)).AutoWrapText(true)
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 8, 0, 0)
		[
			SNew(SHorizontalBox)
			.Visibility_Lambda([]() { return FFSDSUpdater::Get().StackText().IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 3, 0)
			[
				MakeChoice(LOCTEXT("StackCheck", "Compare with this build"), []() { return false; },
					[]() { FFSDSUpdater::Get().CheckStack(/*bFetch=*/true); })
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 3, 0)
			[
				SNew(SBox).Visibility_Lambda([]() { return FFSDSUpdater::Get().CanMatchStack() ? EVisibility::Visible : EVisibility::Collapsed; })
				[
					MakeChoice(LOCTEXT("StackMatch", "Bring the stack in step"), []() { return false; },
						[]() { FFSDSUpdater::Get().MatchStack(); })
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(9, 0, 0, 0)
			[
				SNew(STextBlock)
				.Text_Lambda([]() { return FText::FromString(FFSDSUpdater::Get().StackText()); })
				.ColorAndOpacity_Lambda([]()
				{
					const FFSDSUpdater::EStack S = FFSDSUpdater::Get().GetStackState();
					return FSlateColor(S == FFSDSUpdater::EStack::Differs || S == FFSDSUpdater::EStack::Failed ? MenuUi::Bad
						: S == FFSDSUpdater::EStack::Behind ? MenuUi::Ink : MenuUi::Good);
				})
				.Font(MenuUi::MenuFont(10)).AutoWrapText(true)
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(STextBlock)
			.Text(LOCTEXT("RebuildHint",
				"Python changes in pipeline/ need nothing: Start copies your pipeline code into the container before "
				"every run. Rebuild after changing C++, messages, launch files or a setup.py, or after a git pull: it "
				"builds the pipeline and the backend from your code (seconds to minutes) and restarts them."))
			.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
		]
		;
	TSharedRef<SVerticalBox> Account = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Benchweb", "BENCHWEB")) ]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				FSDSUi::Text(TAttribute<FText>::CreateLambda([this]()
					{
						return BenchPage.IsValid() && !BenchPage->BenchwebLogin().IsEmpty()
							? FText::Format(LOCTEXT("SignedInAs", "Signed in as {0}"), FText::FromString(BenchPage->BenchwebLogin()))
							: BenchPage.IsValid() && !BenchPage->SignInCode().IsEmpty()
							? FText::Format(LOCTEXT("SettingsCode", "Type {0} on GitHub, which opened in your browser."), FText::FromString(BenchPage->SignInCode()))
							: BenchPage.IsValid() && BenchPage->IsSignInWaiting()
							? LOCTEXT("SettingsWaiting", "Waiting for the backend to start: the GitHub code appears here.")
							: BenchPage.IsValid() && !BenchPage->SignInError().IsEmpty()
							? FText::Format(LOCTEXT("SettingsSignInFailed", "Sign-in failed: {0}"), FText::FromString(BenchPage->SignInError()))
							: LOCTEXT("NotSignedIn", "Not signed in.");
					}), 11)
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox).Visibility_Lambda([this]() { return BenchPage.IsValid() && BenchPage->BenchwebLogin().IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed; })
				[
					FSDSUi::Button(LOCTEXT("SettingsSignIn", "Sign in with GitHub"), FSDSUi::EKind::Plain, [this]() { if (BenchPage.IsValid()) BenchPage->SignInNow(); })
				]
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox).Visibility_Lambda([this]() { return BenchPage.IsValid() && !BenchPage->BenchwebLogin().IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed; })
				[
					FSDSUi::Button(LOCTEXT("SignOut", "Sign out"), FSDSUi::EKind::Plain, [this]() { if (BenchPage.IsValid()) BenchPage->SignOut(); })
				]
			]
		]
#if PLATFORM_WINDOWS
		+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Runner", "RUNNER")) ]
		+ SVerticalBox::Slot().AutoHeight()
		[
			FSDSUi::Text(TAttribute<FText>::CreateLambda([this]()
				{
					if (BenchPage.IsValid() && BenchPage->BenchwebLogin().IsEmpty())
						return LOCTEXT("RunnerSignIn", "A runner takes jobs from the benchweb. Sign in with GitHub above to make this PC one.");
					return FFSDSRunnerSetup::IsRunner() ? LOCTEXT("RunnerIs", "This PC is a runner: it takes jobs from the benchweb.")
						: LOCTEXT("RunnerIsNot", "A runner takes jobs from the benchweb. This PC isn't one yet.");
				}), 11)
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(SHorizontalBox)
			.Visibility_Lambda([this]() { return BenchPage.IsValid() && !BenchPage->BenchwebLogin().IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed; })
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 10, 0)
			[
				FSDSUi::Text(LOCTEXT("RunnerWho", "Who can send jobs to this PC as a runner:"), 11)
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
			[
				MakeChoice(LOCTEXT("RunnerOwner", "Only me"), []() { return !FFSDSRunnerSetup::Get().ForTeam(); },
					[this]() { FFSDSRunnerSetup::Get().SetForTeam(Client, false); })
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				MakeChoice(LOCTEXT("RunnerTeam", "The whole team"), []() { return FFSDSRunnerSetup::Get().ForTeam(); },
					[this]() { FFSDSRunnerSetup::Get().SetForTeam(Client, true); })
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(SHorizontalBox)
			.Visibility_Lambda([this]() { return BenchPage.IsValid() && !BenchPage->BenchwebLogin().IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed; })
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 10, 0)
			[
				FSDSUi::Text(LOCTEXT("RunnerWhat", "What it does (click to turn on or off):"), 11)
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
			[
				MakeChoice(LOCTEXT("JobBench", "Benchmarks"), []() { return FFSDSRunnerSetup::Get().Takes(0); },
					[this]() { FFSDSRunnerSetup::Get().SetTakes(Client, 0, !FFSDSRunnerSetup::Get().Takes(0)); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
			[
				MakeChoice(LOCTEXT("JobVhil", "VHIL suite"), []() { return FFSDSRunnerSetup::Get().Takes(1); },
					[this]() { FFSDSRunnerSetup::Get().SetTakes(Client, 1, !FFSDSRunnerSetup::Get().Takes(1)); })
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				MakeChoice(LOCTEXT("JobRelease", "Release builds"), []() { return FFSDSRunnerSetup::Get().Takes(2); },
					[this]() { FFSDSRunnerSetup::Get().SetTakes(Client, 2, !FFSDSRunnerSetup::Get().Takes(2)); })
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
		[
			SNew(STextBlock)
			.Text_Lambda([]() { return FText::FromString(FFSDSRunnerSetup::IsRunner() ? FFSDSRunnerSetup::Get().NotReady() : FString()); })
			.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 8, 0)
			[
				SNew(SBox).Visibility_Lambda([this]() { return BenchPage.IsValid() && !BenchPage->BenchwebLogin().IsEmpty() && !FFSDSRunnerSetup::IsRunner() && !FFSDSRunnerSetup::Get().IsBusy() ? EVisibility::Visible : EVisibility::Collapsed; })
				[
					FSDSUi::Button(LOCTEXT("MakeRunner", "Make this PC a runner"), FSDSUi::EKind::Plain, [this]() { FFSDSRunnerSetup::Get().Install(Client); })
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 8, 0)
			[
				SNew(SBox).Visibility_Lambda([this]() { return BenchPage.IsValid() && !BenchPage->BenchwebLogin().IsEmpty() && FFSDSRunnerSetup::IsRunner() && !FFSDSRunnerSetup::Get().IsBusy() ? EVisibility::Visible : EVisibility::Collapsed; })
				[
					FSDSUi::Button(LOCTEXT("RemoveRunner", "Remove runner"), FSDSUi::EKind::Plain, [this]() { FFSDSRunnerSetup::Get().Remove(Client); })
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Text_Lambda([]() { return FText::FromString(FFSDSRunnerSetup::Get().Text()); })
				.ColorAndOpacity_Lambda([]() { return FSlateColor(FFSDSRunnerSetup::Get().Failed() ? MenuUi::Bad : MenuUi::Ink); })
				.Font(MenuUi::MenuFont(10)).AutoWrapText(true)
			]
		]
#else
		+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Runner", "RUNNER")) ]
		+ SVerticalBox::Slot().AutoHeight()
		[
			FSDSUi::Text(LOCTEXT("RunnerElsewhere",
				"To make this PC a runner, or choose what its runner does, use the benchweb (Add a runner, and Runners)."), 11)
		]
#endif
		;
	TSharedRef<SVerticalBox> Rest = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Controls", "CONTROLS")) ]
		+ SVerticalBox::Slot().AutoHeight() [ Keys ]
		+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("Config", "CONFIGURATION")) ]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(STextBlock)
			.Text(LOCTEXT("ConfigHint",
				"The car, the sensors and the keys live in settings.json. Start the sim with -NoMenu "
				"to skip this menu, or set \"Menu\": {\"Enabled\": false}."))
			.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
		];
	// Taller than a 900-pixel window: without the scroll the last sections are out of reach.
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight() [ FSDSUi::Title(LOCTEXT("SettingsTitle", "Settings")) ]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 10)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
			[
				MakeChoice(LOCTEXT("TabSim", "Sim"), [this]() { return SettingsTab == 0; }, [this]() { SettingsTab = 0; })
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				MakeChoice(LOCTEXT("TabAccount", "Benchweb and runner"), [this]() { return SettingsTab == 1; }, [this]() { SettingsTab = 1; })
			]
		]
		+ SVerticalBox::Slot().FillHeight(1.f)
		[
			SNew(SScrollBox)
			+ SScrollBox::Slot()
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					.Visibility_Lambda([this]() { return SettingsTab == 0 ? EVisibility::SelfHitTestInvisible : EVisibility::Collapsed; })
					+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0, 0, 36, 0) [ Left ]
					+ SHorizontalBox::Slot().FillWidth(1.f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight() [ Right ]
						+ SVerticalBox::Slot().AutoHeight() [ Rest ]
					]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SBox)
					.Visibility_Lambda([this]() { return SettingsTab == 1 ? EVisibility::SelfHitTestInvisible : EVisibility::Collapsed; })
					[ Account ]
				]
			]
		];
}

// ---------------------------------------------------------------------------
// Pause and Finished

TSharedRef<SWidget> SFSDSMenu::BuildRunBox()
{
	const bool bPause = Screen == EScreen::Pause;
	const FString What = Last.IsSet()
		? FString::Printf(TEXT("%s  ·  %s"), *Last->Track.Name, *FFSDSMenu::EventName(Last->Event, Last->bPractice))
		: FString();

	auto Stat = [this](const FText& Label, TFunction<FString(const FFSDSRefereeState&)> Value) -> TSharedRef<SWidget>
	{
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox).WidthOverride(130.f)
				[
					SNew(STextBlock).Text(Label).Font(MenuUi::MenuFont(11)).ColorAndOpacity(MenuUi::Muted)
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(STextBlock)
				.Text_Lambda([this, Value]()
				{
					const AFSDSReferee* R = Referee.Get();
					return R ? FText::FromString(Value(R->GetState())) : FText::GetEmpty();
				})
				.Font(MenuUi::MenuFont(11, TEXT("Bold"))).ColorAndOpacity(MenuUi::Ink)
			];
	};

	TSharedRef<SVerticalBox> Buttons = SNew(SVerticalBox);
	if (bPause)
	{
		Buttons->AddSlot().AutoHeight().Padding(0, 4)
		[
			MakeBigButton(Last.IsSet() && Last->bAutonomous ? LOCTEXT("BackToRun", "Back to the run") : LOCTEXT("Resume", "Resume"),
			MenuUi::GoBtn, OnResume)
		];
	}
	Buttons->AddSlot().AutoHeight().Padding(0, 4)
	[
		MakeBigButton(bPause ? LOCTEXT("Restart", "Restart run") : LOCTEXT("Again", "Drive again"),
			bPause ? MenuUi::SecondBtn : MenuUi::GoBtn, OnRestart)
	];
	Buttons->AddSlot().AutoHeight().Padding(0, 4)
	[
		MakeBigButton(LOCTEXT("MainMenu", "Main menu"), MenuUi::SecondBtn, OnMainMenu)
	];
	// why Drive again or Restart didn't
	Buttons->AddSlot().AutoHeight().Padding(3, 8, 3, 0)
	[
		SNew(STextBlock)
		.Text_Lambda([this]() { return FText::FromString(Message); })
		.Visibility_Lambda([this]() { return Message.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
		.ColorAndOpacity_Lambda([this]() { return FSlateColor(bMessageError ? MenuUi::Bad : MenuUi::Good); })
		.Font(MenuUi::MenuFont(10)).AutoWrapText(true)
	];

	return SNew(SOverlay)
		+ SOverlay::Slot()
		[
			SNew(SBorder).BorderImage(MenuUi::White()).BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.45f))
		]
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
		[
			SNew(SBox).WidthOverride(440.f)
			[
				SNew(SBorder)
				.BorderImage(MenuUi::White())
				.BorderBackgroundColor(MenuUi::Ground)
				.Padding(FMargin(28.f, 24.f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock)
						.Text(!bPause && Last.IsSet() && Last->bAutonomous && Results.IsValid() && Results->Num() > 0 && !Results->Last().bFinished
							? LOCTEXT("RunStopped", "RUN STOPPED")
							: !bPause ? LOCTEXT("RunDone", "RUN FINISHED")
							: bPipelineDriving || (Last.IsSet() && Last->bAutonomous) ? LOCTEXT("AutoRunning", "THE PIPELINE IS DRIVING")
							: LOCTEXT("Paused", "PAUSED"))
						.Font(MenuUi::MenuFont(22, TEXT("Title"))).ColorAndOpacity(MenuUi::Accent)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 0)
					[
						SNew(STextBlock).Text(FText::FromString(What)).Font(MenuUi::MenuFont(11)).ColorAndOpacity(MenuUi::Muted)
					]
					+ SVerticalBox::Slot().AutoHeight() [ MakeHeading(LOCTEXT("ThisRun", "THIS RUN")) ]
					+ SVerticalBox::Slot().AutoHeight()
					[
						Stat(LOCTEXT("SLaps", "Laps"), [bP = Last.IsSet() && Last->bPractice](const FFSDSRefereeState& S)
						{
							return bP ? FString::FromInt(S.Laps.Num())
								: FString::Printf(TEXT("%d / %d"), S.Laps.Num(), S.RequiredLaps);
						})
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						Stat(LOCTEXT("SBest", "Best lap"), [](const FFSDSRefereeState& S)
						{
							if (S.Laps.Num() == 0) return FString(TEXT("--"));
							return MenuUi::Seconds(FMath::Min(S.Laps));
						})
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						Stat(LOCTEXT("STotal", "Total"), [](const FFSDSRefereeState& S)
						{
							if (S.Laps.Num() == 0) return FString(TEXT("--"));
							float T = 0.f;
							for (float L : S.Laps) T += L;
							return MenuUi::Seconds(T);
						})
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						Stat(LOCTEXT("SCones", "Cones down"), [](const FFSDSRefereeState& S)
						{
							return FString::FromInt(S.DooCounter);
						})
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						Stat(LOCTEXT("SOff", "Off course"), [](const FFSDSRefereeState& S)
						{
							return FString::FromInt(S.OffTrackCounter);
						})
					]
						+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
						[
							SNew(STextBlock)
							.Visibility_Lambda([this, bPause]()
							{
								return !bPause && Last.IsSet() && Last->bAutonomous ? EVisibility::Visible : EVisibility::Collapsed;
							})
							.Text_Lambda([this]()
							{
								if (!Results.IsValid() || Results->Num() == 0) return FText::GetEmpty();
								const FFSDSRunResult& R = Results->Last();
								// A run stopped short has no FS time worth showing.
								FString S = !R.bFinished
									? FString(TEXT("The car was stopped before the finish (EBS). RES shows in the session log "
										"(Jobs, Drives and bags); otherwise the pipeline stopped it itself, its safety watchdog or a failure: "
										"its own log says why (docker compose logs dv_pipeline_stack)."))
									: R.bScored ? ScoreText(R) : FString(TEXT("Asking Mission Control for the score..."));
								if (R.bBag) S += TEXT("\nBag recorded: it shows in Drives and bags once it is copied out (a few minutes).");
								return FText::FromString(S);
							})
							.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Ink).AutoWrapText(true)
						]
						// The box over an autonomous run: the emergency stop and the sim's pause.
						+ SVerticalBox::Slot().AutoHeight().Padding(0, 14, 0, 0)
						[
							SNew(SVerticalBox)
							.Visibility_Lambda([this, bPause]()
							{
								return bPause && Last.IsSet() && Last->bAutonomous && Client.IsValid() ? EVisibility::Visible : EVisibility::Collapsed;
							})
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0, 0, 3, 0)
								[
									MakeChoice(TAttribute<FText>::CreateLambda([this]()
										{
											return bResActive ? LOCTEXT("ResRelease", "Release RES") : LOCTEXT("ResStop", "RES: stop the car");
										}),
										[this]() { return bResActive; },
										[this]()
										{
											const bool bRelease = bResActive;
											TWeakPtr<SFSDSMenu> Weak = SharedThis(this);
											Client->Post(bRelease ? TEXT("/api/res/release") : TEXT("/api/res/activate"), nullptr,
												[Weak, bRelease](const FFSDSMcReply& R)
											{
												TSharedPtr<SFSDSMenu> M = Weak.Pin();
												if (!M) return;
												if (R.Ok()) M->bResActive = !bRelease;
												M->RunNote = R.Ok() ? (bRelease ? TEXT("RES released.") : TEXT("RES active: the car is held."))
													: FString::Printf(TEXT("RES failed: %s"), *R.Error);
											}, 10.f);
										})
								]
								+ SHorizontalBox::Slot().FillWidth(1.f)
								[
									// Resume only: a pause during the run ends it (/dv/status goes stale).
									SNew(SBox).IsEnabled_Lambda([this]() { return bSimPaused; })
									[
									MakeChoice(TAttribute<FText>::CreateLambda([this]()
										{
											return bSimPaused ? LOCTEXT("SimResume", "Resume the sim") : LOCTEXT("SimPause", "Pause the sim");
										}),
										[this]() { return bSimPaused; },
										[this]()
										{
											const bool bResume = bSimPaused;
											TWeakPtr<SFSDSMenu> Weak = SharedThis(this);
											Client->Post(bResume ? TEXT("/api/sim/resume") : TEXT("/api/sim/pause"), nullptr,
												[Weak, bResume](const FFSDSMcReply& R)
											{
												TSharedPtr<SFSDSMenu> M = Weak.Pin();
												if (!M) return;
												if (R.Ok()) M->bSimPaused = !bResume;
												M->RunNote = R.Ok() ? (bResume ? TEXT("Resumed.") : TEXT("Paused: the sim and the pipeline's clock stand still."))
													: FString::Printf(TEXT("Failed: %s"), *R.Error);
											}, 10.f);
										})
									]
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
							[
								SNew(STextBlock)
								.Text(LOCTEXT("NoPause", "No pause while the pipeline drives: it would end the run."))
								.Visibility_Lambda([this]() { return bSimPaused ? EVisibility::Collapsed : EVisibility::Visible; })
								.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
							]
							// What the pipeline sees, drawn over the track (FFSDSPipelineView).
							+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
							[
								MakeChoice(TAttribute<FText>::CreateLambda([]()
									{
										return FFSDSPipelineView::Get().IsShown()
											? LOCTEXT("PipeViewHide", "Pipeline view: on (click to hide)")
											: LOCTEXT("PipeViewShow", "Pipeline view: off (click to show)");
									}),
									[]() { return FFSDSPipelineView::Get().IsShown(); },
									[]() { FFSDSPipelineView::Get().SetShown(!FFSDSPipelineView::Get().IsShown()); })
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
							[
								SNew(STextBlock)
								.Text_Lambda([]()
								{
									if (!FFSDSPipelineView::Get().IsShown()) return FText::GetEmpty();
									return FFSDSPipelineView::Get().IsReceiving()
										? LOCTEXT("PipeViewLegend", "Over the track: magenta crosses are this scan's detected cones, white "
											"rings the SLAM map, the pink arrow where SLAM puts the car, green the planned path, "
											"blue and yellow the cone chains it follows. The map sliding off the real cones is SLAM drift.")
										: LOCTEXT("PipeViewNone", "Nothing from the pipeline yet: its viz_relay sends the view once "
											"the stack runs (Settings, Rebuild pipeline, if the stack predates it).");
								})
								.Visibility_Lambda([]() { return FFSDSPipelineView::Get().IsShown() ? EVisibility::Visible : EVisibility::Collapsed; })
								.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
							[
								SNew(STextBlock).Text_Lambda([this]() { return FText::FromString(RunNote); })
								.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted).AutoWrapText(true)
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0, 18, 0, 0)
						[
							Buttons
						]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 10, 0, 0)
					[
						SNew(STextBlock)
						.Text(!bPause ? FText::GetEmpty()
							: Last.IsSet() && Last->bAutonomous ? LOCTEXT("EscBack", "The run goes on behind this box. Main menu stops it.")
							: bPipelineDriving ? LOCTEXT("EscNoPause", "Not paused: pausing would end the pipeline's run. Esc closes this box.")
							: LOCTEXT("EscResume", "Esc: resume"))
						.AutoWrapText(true)
						.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted)
					]
				]
			]
		];
}

// ---------------------------------------------------------------------------
// Tracks

void SFSDSMenu::SetLocation(const FString& InLocation)
{
	Location = InLocation;
	// A venue has no acceleration straight or skidpad: go to one of its laps.
	if (!Location.IsEmpty() && !bPractice
		&& (Event == EFSDSEventType::Acceleration || Event == EFSDSEventType::Skidpad))
	{
		Event = EFSDSEventType::Autocross;
	}
	SetEvent(Event, bPractice);
}

TSharedPtr<const FSDSVenue::FVenue> SFSDSMenu::FindVenue(const FString& Name) const
{
	for (const FSDSVenue::FVenueRef& V : Venues)
	{
		if (V->Name == Name) return V;
	}
	return nullptr;
}

bool SFSDSMenu::FitsEvent(const FFSDSMenuTrack& Track) const
{
	const FString Name = Track.Name.ToLower();
	const bool bAccel = Name.Contains(TEXT("acceleration"));
	const bool bSkid = Name.Contains(TEXT("skidpad"));
	if (bPractice) return true;
	switch (Event)
	{
	case EFSDSEventType::Acceleration: return bAccel;
	case EFSDSEventType::Skidpad:      return bSkid;
	// One run: a lap of a loop, or an open track from its start gate to its
	// finish gate (the referee times both).
	case EFSDSEventType::Autocross:    return !bAccel && !bSkid;
	default:                           return !bAccel && !bSkid && Track.bClosed;   // laps need a loop
	}
}

bool SFSDSMenu::Fits(const FFSDSMenuTrack& Track) const
{
	if (!Location.IsEmpty() && Track.Venue != Location) return false;
	if (!Search.IsEmpty() && !Track.Name.Contains(Search)) return false;   // ignores case
	return FitsEvent(Track);
}

TArray<int32> SFSDSMenu::ShownTracks() const
{
	TArray<int32> Out;
	if (!Location.IsEmpty() || Venues.Num() == 0)
	{
		for (int32 i = 0; i < Tracks.Num(); ++i)
		{
			if (Fits(Tracks[i])) Out.Add(i);
		}
		return Out;
	}
	// Anywhere: the open floor's tracks, then each venue's, in the venues' order.
	TArray<FString> Groups = { FString() };
	for (const FSDSVenue::FVenueRef& V : Venues) Groups.Add(V->Name);
	for (const FString& G : Groups)
	{
		for (int32 i = 0; i < Tracks.Num(); ++i)
		{
			if (Tracks[i].Venue == G && Fits(Tracks[i])) Out.Add(i);
		}
	}
	return Out;
}

int32 SFSDSMenu::CountAt(const FString& Venue) const
{
	int32 N = 0;
	for (const FFSDSMenuTrack& T : Tracks)
	{
		if ((Venue.IsEmpty() || T.Venue == Venue) && FitsEvent(T)) ++N;
	}
	return N;
}

FText SFSDSMenu::EventHint() const
{
	if (bPractice) return LOCTEXT("HPractice", "Any track. Open tracks end at the finish gate; on a loop, laps are counted until you stop.");
	switch (Event)
	{
	case EFSDSEventType::Acceleration: return LOCTEXT("HAccel", "A 75 m straight from a standing start.");
	case EFSDSEventType::Skidpad:      return LOCTEXT("HSkid", "The figure of eight: two laps right, two left.");
	case EFSDSEventType::Autocross:    return LOCTEXT("HAuto", "One timed run: a lap of a closed track, or an open track from start to finish.");
	case EFSDSEventType::Trackdrive:   return LOCTEXT("HTrack", "Several laps of a closed track.");
	default:                           return FText::GetEmpty();
	}
}

void SFSDSMenu::RebuildTrackList()
{
	if (!DriveList.IsValid()) return;
	DriveList->ClearChildren();
	const TArray<int32> Shown = ShownTracks();
	const bool bGroups = Location.IsEmpty() && Venues.Num() > 0;
	const FString* Group = nullptr;
	for (const int32 i : Shown)
	{
		const FFSDSMenuTrack& T = Tracks[i];
		if (bGroups && (!Group || *Group != T.Venue))
		{
			Group = &T.Venue;
			const TSharedPtr<const FSDSVenue::FVenue> V = FindVenue(T.Venue);
			const FString Title = V.IsValid() ? V->Title : TEXT("Open floor");
			DriveList->AddSlot().Padding(4, i == Shown[0] ? 0 : 10, 0, 3)
			[
				SNew(STextBlock).Text(FText::FromString(Title.ToUpper()))
				.Font(MenuUi::MenuFont(9, TEXT("Bold"))).ColorAndOpacity(MenuUi::Muted)
			];
		}
		const FString Counts = FString::Printf(TEXT("%d cones"), T.Blue + T.Yellow + T.Orange);
		DriveList->AddSlot().Padding(0, 1)
		[
			SNew(SButton)
			.IsFocusable(false)
			.ContentPadding(FMargin(10.f, 5.f))
			.ButtonStyle(&FSDSTheme::FlatButton())
			.ButtonColorAndOpacity_Lambda([this, i]()
			{
				return FSlateColor(Selected == i ? MenuUi::PlainBtn : MenuUi::Off);
			})
			.OnClicked_Lambda([this, i]()
			{
				SelectTrack(i);
				return FReply::Handled();
			})
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0, 0, 12, 0)
				[
					SNew(STextBlock)
					.Text(FText::FromString(T.Name))
					.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
					.Font(MenuUi::MenuFont(11, TEXT("Bold")))
					.ColorAndOpacity_Lambda([this, i]() { return FSlateColor(Selected == i ? MenuUi::Accent : MenuUi::Ink); })
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(STextBlock).Text(FText::FromString(Counts)).Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted)
				]
			]
		];
	}
	if (Shown.Num() == 0)
	{
		DriveList->AddSlot()
		[
			SNew(STextBlock).Text(Search.IsEmpty() ? LOCTEXT("NoTracks", "No track for this event in the tracks folders.")
				: FText::Format(LOCTEXT("NoMatch", "No track for this event matches \"{0}\"."), FText::FromString(Search)))
			.Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Bad)
		];
	}
}

FString SFSDSMenu::ScoreText(const FFSDSRunResult& R)
{
	FString S = FString::Printf(TEXT("FS time %.2f s (cones +%.1f s, off course +%.1f s)"),
		R.Corrected, R.DooPenalty, R.OcPenalty);
	S += R.bHasReference
		? FString::Printf(TEXT("   %.1f of %.0f points (reference %.2f s)"), R.Points, R.MaxPoints, R.Reference)
		: FString(TEXT("   no points: set a reference time on the Drive page"));
	return S;
}

namespace MenuScoring { static const TCHAR* Section = TEXT("FSDSScoring"); }

FString SFSDSMenu::ReferenceKey() const
{
	if (!Tracks.IsValidIndex(Selected)) return FString();
	// Per event and track: T_best is the fastest time on that course.
	return FString::Printf(TEXT("Ref_%d_%s"), (int32)Event, *Tracks[Selected].Name);
}

const FString& SFSDSMenu::Reference() const
{
	const FString Key = ReferenceKey();
	if (Key != ReferenceFor)
	{
		ReferenceFor = Key;
		ReferenceText.Reset();
		if (GConfig && !Key.IsEmpty())
		{
			GConfig->GetString(MenuScoring::Section, *Key, ReferenceText, GGameUserSettingsIni);
		}
	}
	return ReferenceText;
}

void SFSDSMenu::SetReference(const FString& Seconds)
{
	const FString Key = ReferenceKey();
	if (Key.IsEmpty() || !GConfig) return;
	ReferenceFor = Key;
	ReferenceText = Seconds;
	if (Seconds.IsEmpty()) GConfig->RemoveKey(MenuScoring::Section, *Key, GGameUserSettingsIni);
	else GConfig->SetString(MenuScoring::Section, *Key, *Seconds, GGameUserSettingsIni);
	GConfig->Flush(false, GGameUserSettingsIni);
}

FString SFSDSMenu::WhyKept(const FString& Name)
{
	// Same rule as protected_reason in tools/mission_control/backend/track_validators.py.
	if (Name == TEXT("acceleration") || Name == TEXT("skidpad"))
		return TEXT("Official event track: it can't be deleted.");
	if (Name.StartsWith(TEXT("stress_")))
		return TEXT("Test track kept in the repo: it can't be deleted.");
	return FString();
}

void SFSDSMenu::DeleteTrack()
{
	if (bTrackBusy || !Client.IsValid() || !Tracks.IsValidIndex(Selected)) return;
	const FString Name = Tracks[Selected].Name;
	if (!WhyKept(Name).IsEmpty()) return;
	// Two clicks: the first arms it for 4 s.
	if (FPlatformTime::Seconds() >= DeleteArmedUntil || DeleteArmedFor != Name)
	{
		DeleteArmedFor = Name;
		DeleteArmedUntil = FPlatformTime::Seconds() + 4.0;
		return;
	}
	DeleteArmedUntil = 0.0;
	bTrackBusy = true;
	SetMessage(FString::Printf(TEXT("Deleting %s..."), *Name), false);
	TWeakPtr<SFSDSMenu> Weak = SharedThis(this);
	Client->Delete(FString::Printf(TEXT("/api/track/%s"), *FFSDSMissionControlClient::EncodeSegment(Name + TEXT(".csv"))),
		[Weak, Name](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSMenu> M = Weak.Pin();
		if (!M) return;
		M->bTrackBusy = false;
		if (!R.Ok())
		{
			// The backend says "Cannot delete: <why>"; drop its prefix so it doesn't repeat ours.
			FString Why = R.Error;
			Why.RemoveFromStart(TEXT("Cannot delete: "));
			M->SetMessage(FString::Printf(TEXT("Couldn't delete %s: %s"), *Name, *Why), true);
			return;
		}
		M->OnTracksChanged.ExecuteIfBound();
		M->SetMessage(FString::Printf(TEXT("Deleted %s."), *Name), false);
	});
}

void SFSDSMenu::FetchLog()
{
	if (bLogLoading || !Client.IsValid()) return;
	bLogLoading = true;
	LogNote = TEXT("Loading...");
	TWeakPtr<SFSDSMenu> Weak = SharedThis(this);
	Client->Get(TEXT("/api/session/log"), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSMenu> M = Weak.Pin();
		if (!M) return;
		M->bLogLoading = false;
		const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
		if (!R.Ok() || !R.Body.IsValid() || !R.Body->TryGetArray(Items))
		{
			M->LogNote = FString::Printf(TEXT("Couldn't get the log: %s"), R.Error.IsEmpty() ? TEXT("malformed reply") : *R.Error);
			return;
		}
		M->LogLines.Reset();
		for (const TSharedPtr<FJsonValue>& Item : *Items)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			if (!Item.IsValid() || !Item->TryGetObject(O)) continue;
			FLogLine L;
			FString Stamp;
			(*O)->TryGetStringField(TEXT("timestamp"), Stamp);
			(*O)->TryGetStringField(TEXT("type"), L.Type);
			(*O)->TryGetStringField(TEXT("message"), L.Text);
			int32 T = INDEX_NONE;
			L.Time = Stamp.FindChar(TEXT('T'), T) ? Stamp.Mid(T + 1, 8) : Stamp;   // as the web UI shows it
			M->LogLines.Add(MoveTemp(L));
		}
		M->LogNote = FString::Printf(TEXT("%d events in this session."), M->LogLines.Num());
		M->RebuildLogBox();
	});
}

void SFSDSMenu::RebuildLogBox()
{
	if (!LogBox.IsValid()) return;
	LogBox->ClearChildren();
	// Newest first, as the runs.
	for (int32 i = LogLines.Num() - 1; i >= 0; --i)
	{
		const FLogLine& L = LogLines[i];
		LogBox->AddSlot().AutoHeight().Padding(0, 1)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox).WidthOverride(70.f)
				[
					SNew(STextBlock).Text(FText::FromString(L.Time)).Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Muted)
				]
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox).WidthOverride(110.f)
				[
					SNew(STextBlock).Text(FText::FromString(L.Type)).Font(MenuUi::MenuFont(10, TEXT("Bold")))
					.ColorAndOpacity(L.Type.Contains(TEXT("error")) ? MenuUi::Bad : MenuUi::Ink)
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(STextBlock).Text(FText::FromString(L.Text)).Font(MenuUi::MenuFont(10)).ColorAndOpacity(MenuUi::Ink).AutoWrapText(true)
			]
		];
	}
}

void SFSDSMenu::SaveLog()
{
	if (!Client.IsValid()) return;
	LogNote = TEXT("Saving...");
	TWeakPtr<SFSDSMenu> Weak = SharedThis(this);
	Client->Get(TEXT("/api/session/export"), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSMenu> M = Weak.Pin();
		if (!M) return;
		const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
		if (!R.Ok() || !R.Body.IsValid() || !R.Body->TryGetArray(Items))
		{
			M->LogNote = FString::Printf(TEXT("Couldn't save the log: %s"), R.Error.IsEmpty() ? TEXT("malformed reply") : *R.Error);
			return;
		}
		// Where the panel saves it too: Documents/IFSSIM/SessionLogs.
		FString Json;
		const TSharedRef<TJsonWriter<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>::Create(&Json);
		FJsonSerializer::Serialize(*Items, Writer);
		FString File = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPlatformProcess::UserDir(), TEXT("IFSSIM"), TEXT("SessionLogs"),
			FString::Printf(TEXT("session_%s.json"), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")))));
		const bool bOk = FFileHelper::SaveStringToFile(Json, *File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		FPaths::MakePlatformFilename(File);
		M->LogNote = bOk ? FString::Printf(TEXT("Saved %d events to %s"), Items->Num(), *File)
			: FString::Printf(TEXT("Couldn't write %s"), *File);
	});
}

void SFSDSMenu::SetTracks(const TArray<FFSDSMenuTrack>& InTracks, const TArray<FSDSVenue::FVenueRef>& InVenues)
{
	// Keep the selected track by name: indices shift when one is added.
	FString Keep = Tracks.IsValidIndex(Selected) ? Tracks[Selected].Name : FString();
	Tracks = InTracks;
	Venues = InVenues;
	if (!Location.IsEmpty() && !FindVenue(Location).IsValid()) Location.Reset();
	if (LocationPicker.IsValid()) LocationPicker->SetVenues(Venues);
	Selected = Tracks.IndexOfByPredicate([&](const FFSDSMenuTrack& T) { return T.Name == Keep; });
	if (EditorPage.IsValid()) EditorPage->SetTracks(Tracks, Venues);
	SetEvent(Event, bPractice);   // redraws the list, and picks a track if the old one went
}

void SFSDSMenu::SelectTrack(int32 Index)
{
	Selected = Tracks.IsValidIndex(Index) ? Index : INDEX_NONE;
	Message.Reset();

	TArray<SFSDSTrackMap::FCone> Cones;
	if (Selected != INDEX_NONE)
	{
		SFSDSTrackMap::LoadCsv(Tracks[Selected].Path, Cones);
	}
	if (DriveMap.IsValid())
	{
		// A venue track shows its surroundings, placed by its sidecar, and
		// the clutter of its own the sidecar adds near its cones.
		TSharedPtr<const FSDSVenue::FVenue> V = Selected != INDEX_NONE ? FindVenue(Tracks[Selected].Venue) : nullptr;
		FVector2D Shift = FVector2D::ZeroVector;
		TArray<FSDSVenue::FProp> Own;
		if (V.IsValid() && !FSDSVenue::TrackShift(*V, Tracks[Selected].Path, Shift, &Own)) V.Reset();
		if (V.IsValid() && Own.Num() > 0)
		{
			TSharedRef<FSDSVenue::FVenue> WithOwn = MakeShared<FSDSVenue::FVenue>(*V);
			WithOwn->Props.Append(Own);
			V = WithOwn;
		}
		DriveMap->SetVenue(V, Shift);
		DriveMap->SetCones(MoveTemp(Cones));
	}
}

void SFSDSMenu::SetEvent(EFSDSEventType InEvent, bool bInPractice)
{
	Event = InEvent;
	bPractice = bInPractice;
	if (bPractice) bAutonomous = false;   // Practice is manual
	Message.Reset();
	RebuildTrackList();

	// Keep the track if it is still shown, else the first one that is.
	if (!Tracks.IsValidIndex(Selected) || !Fits(Tracks[Selected]))
	{
		const TArray<int32> Shown = ShownTracks();
		Selected = Shown.Num() > 0 ? Shown[0] : INDEX_NONE;
	}
	SelectTrack(Selected);
}

FText SFSDSMenu::TrackSummary(int32 Index) const
{
	if (!Tracks.IsValidIndex(Index)) return FText::GetEmpty();
	const FFSDSMenuTrack& T = Tracks[Index];
	FString S = T.Name;   // the counts are in the map's legend
	if (const TSharedPtr<const FSDSVenue::FVenue> V = FindVenue(T.Venue)) S += TEXT("   ·   ") + V->Title;
	if (T.bDrawn) S += TEXT("   ·   made with the track creator");
	if (!T.bClosed) S += TEXT("   ·   open: Autocross or Practice");
	return FText::FromString(S);
}

#undef LOCTEXT_NAMESPACE
