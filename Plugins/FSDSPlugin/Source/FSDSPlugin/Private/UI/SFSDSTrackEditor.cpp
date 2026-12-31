#include "UI/SFSDSTrackEditor.h"
#include "UI/FSDSRunnerLink.h"
#include "UI/FSDSTheme.h"

#include "UI/FSDSMissionControlClient.h"
#include "UI/SFSDSTrackCanvas.h"

#include "Misc/Paths.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSeparator.h"
#include "Widgets/Layout/SUniformGridPanel.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#include "UI/FSDSWidgets.h"

#define LOCTEXT_NAMESPACE "FSDSTrackEditor"

// Always qualified (EditorUi::...): other UI files share the unity blob.
namespace EditorUi
{
	// The menu's palette.
	const FLinearColor Accent = FSDSTheme::Gold;
	const FLinearColor Ink = FSDSTheme::Ink;
	const FLinearColor Muted = FSDSTheme::Muted;
	const FLinearColor Good = FSDSTheme::Good;
	const FLinearColor Warn = FSDSTheme::Warn;
	const FLinearColor Bad = FSDSTheme::Bad;
	const FLinearColor Box = FSDSTheme::Card;
	const FLinearColor PlainBtn = FSDSTheme::PlainBtn;
	const FLinearColor SecondBtn = FSDSTheme::SecondBtn;
	const FLinearColor GoBtn = FSDSTheme::GoBtn;
	const FLinearColor SaveBtn = FSDSTheme::GoBtn;
	const FLinearColor Off(0.f, 0.f, 0.f, 0.f);

	constexpr double DebounceS = 0.25;
	constexpr double ArmS = 4.0;

	FSlateFontInfo EdFont(int32 Size, const TCHAR* Weight = TEXT("Regular"))
	{
		return FSDSTheme::Font(Size, Weight);
	}

	TSharedRef<SWidget> Heading(const FText& Title)
	{
		return SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 12, 0, 5)
			[
				SNew(SSeparator).Thickness(1.f).ColorAndOpacity(FLinearColor(1, 1, 1, 0.08f))
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
			[
				SNew(STextBlock).Text(Title).Font(EdFont(10, TEXT("Bold"))).ColorAndOpacity(Accent)
			];
	}

	TSharedRef<SWidget> Button(TAttribute<FText> Label, FLinearColor Color, TFunction<void()> OnClick,
		TAttribute<bool> Enabled = true, int32 Size = 10)
	{
		return SNew(SButton)
			.IsFocusable(false)
			.ButtonStyle(&FSDSTheme::FlatButton())
			.ButtonColorAndOpacity(Color)
			.ContentPadding(FMargin(10.f, 5.f))
			.HAlign(HAlign_Center)
			.IsEnabled(Enabled)
			.OnClicked_Lambda([OnClick]() { OnClick(); return FReply::Handled(); })
			[
				SNew(STextBlock).Text(Label).Font(EdFont(Size, TEXT("Bold"))).ColorAndOpacity(FLinearColor::White)
			];
	}

	/** A toggle that reads as on (accent text) or off, like the menu's choices. */
	TSharedRef<SWidget> Choice(const FText& Label, TFunction<bool()> IsOn, TFunction<void()> OnPick)
	{
		return FSDSUi::Choice(Label, MoveTemp(IsOn), MoveTemp(OnPick));
	}

	/** A labelled number box. */
	template <typename T>
	TSharedRef<SWidget> Num(const FText& Label, TFunction<T()> Get, TFunction<void(T)> Set, T Min, T Max, T Delta, float BoxWidth = 76.f)
	{
		return SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock).Text(Label).Font(EdFont(8, TEXT("Bold"))).ColorAndOpacity(Muted)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 0)
			[
				SNew(SBox).WidthOverride(BoxWidth)
				[
					SNew(SSpinBox<T>)
					.MinValue(Min).MaxValue(Max).Delta(Delta)
					.Font(EdFont(10))
					.Value_Lambda([Get]() { return Get(); })
					.OnValueChanged_Lambda([Set](T V) { Set(V); })
				]
			];
	}

	/** A number that may be unset (empty means "the track's own"). */
	TSharedRef<SWidget> OptNum(const FText& Label, TFunction<TOptional<float>()> Get, TFunction<void(TOptional<float>)> Set,
		float BoxWidth = 64.f)
	{
		return SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock).Text(Label).Font(EdFont(8, TEXT("Bold"))).ColorAndOpacity(Muted)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 0)
			[
				SNew(SBox).WidthOverride(BoxWidth)
				[
					SNew(SEditableTextBox)
					.Font(EdFont(10))
					.HintText(LOCTEXT("Own", "track's"))
					.Text_Lambda([Get]()
					{
						const TOptional<float> V = Get();
						return V.IsSet() ? FText::AsNumber(*V) : FText::GetEmpty();
					})
					.OnTextCommitted_Lambda([Set](const FText& T, ETextCommit::Type)
					{
						const FString S = T.ToString().TrimStartAndEnd();
						if (S.IsEmpty()) Set(TOptional<float>());
						else if (S.IsNumeric()) Set(FCString::Atof(*S));
					})
				]
			];
	}
}

void SFSDSTrackEditor::Construct(const FArguments& InArgs)
{
	State = InArgs._State.IsValid() ? InArgs._State : MakeShared<FSDSTrackSpec::FEditorState>();
	Client = InArgs._Client;
	Tracks = InArgs._Tracks;
	Venues = InArgs._Venues;
	OnTestDrive = InArgs._OnTestDrive;
	OnSaved = InArgs._OnSaved;
	OnStartStack = InArgs._OnStartStack;

	ChildSlot
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f) [ BuildLeft() ]
		+ SHorizontalBox::Slot().AutoWidth().Padding(20, 0, 0, 0)
		[
			SNew(SBox).WidthOverride(380.f) [ BuildRight() ]
		]
	];
	RebuildSections();
	if (Canvas) Canvas->SetVenue(FindVenue(State->Venue));

	// Is the backend there? The first preview tells too, but a blank page has none.
	if (Client.IsValid())
	{
		TWeakPtr<SFSDSTrackEditor> Weak = StaticCastSharedRef<SFSDSTrackEditor>(AsShared());
		Client->Get(TEXT("/api/track/list"), [Weak](const FFSDSMcReply& R)
		{
			if (TSharedPtr<SFSDSTrackEditor> E = Weak.Pin())
			{
				E->bBackendUp = R.Reached();
				E->bBackendKnown = true;
			}
		});
	}
	bDirty = State->Spec->Enough();   // a track left open: preview it again
	ChangedAt = 0.0;
	RegisterActiveTimer(0.1f, FWidgetActiveTimerDelegate::CreateSP(this, &SFSDSTrackEditor::Poll));
}

// ---------------------------------------------------------------------------
// Layout

TSharedRef<SWidget> SFSDSTrackEditor::BuildLeft()
{
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(STextBlock).Text(LOCTEXT("Title", "Draw a track"))
				.Font(EditorUi::EdFont(20, TEXT("Title"))).ColorAndOpacity(EditorUi::Ink)
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(3, 0)
			[
				EditorUi::Choice(LOCTEXT("ModeClick", "Click points"),
					[this]() { return Canvas.IsValid() && !Canvas->IsFreehand(); },
					[this]() { if (Canvas) Canvas->SetFreehand(false); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(3, 0)
			[
				EditorUi::Choice(LOCTEXT("ModeFree", "Freehand"),
					[this]() { return Canvas.IsValid() && Canvas->IsFreehand(); },
					[this]() { if (Canvas) Canvas->SetFreehand(true); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(12, 0, 3, 0)
			[
				EditorUi::Button(LOCTEXT("Fit", "Fit view"), EditorUi::PlainBtn, [this]() { if (Canvas) Canvas->FitView(); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(3, 0)
			[
				EditorUi::Button(LOCTEXT("Clear", "Clear"), EditorUi::PlainBtn, [this]()
				{
					State->Spec->Points.Reset();
					State->Spec->Sections.Reset();
					if (Canvas) Canvas->ClearSelection();
					RebuildSections();
					SpecChanged();
				})
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(3, 0)
			[
				EditorUi::Button(LOCTEXT("New", "New track"), EditorUi::PlainBtn, [this]() { NewTrack(); })
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 6)
		[
			SNew(STextBlock).Text(LOCTEXT("About", "Draw or generate tracks, to drive and to benchmark on."))
			.Font(EditorUi::EdFont(10)).ColorAndOpacity(EditorUi::Muted)
		]
		+ SVerticalBox::Slot().FillHeight(1.f).Padding(0, 10, 0, 0)
		[
			SAssignNew(Canvas, SFSDSTrackCanvas)
			.Spec(State->Spec)
			.OnChanged(FSimpleDelegate::CreateSP(this, &SFSDSTrackEditor::SpecChanged))
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 8, 0, 0)
		[
			SNew(STextBlock)
			.Text_Lambda([this]()
			{
				return Canvas.IsValid() && Canvas->IsFreehand()
					? LOCTEXT("HintFree", "Drag to draw the whole path in one stroke; it becomes control points you can then move in Click points.")
					: LOCTEXT("HintClick", "Click to add a point (after the selected one). Drag a point to move it, drag the background "
						"or right-drag to pan, scroll to zoom. Delete removes the selected point. Point 0 (green) is the start; "
						"the car drives toward point 1. The green square is the floor. On a venue, keep the cones inside its lot (the grey outline).");
			})
			.Font(EditorUi::EdFont(9)).ColorAndOpacity(EditorUi::Muted).AutoWrapText(true)
		];
}

void SFSDSTrackEditor::SetTracks(const TArray<FFSDSMenuTrack>& InTracks, const TArray<FSDSVenue::FVenueRef>& InVenues)
{
	Tracks = InTracks;
	Venues = InVenues;
	if (!State->Venue.IsEmpty() && !FindVenue(State->Venue).IsValid()) State->Venue.Reset();
	if (Canvas) Canvas->SetVenue(FindVenue(State->Venue));
	if (VenuePicker.IsValid()) VenuePicker->SetVenues(Venues);
	if (OpenListBox.IsValid()) OpenListBox->SetContent(BuildOpenList());
}

TSharedPtr<const FSDSVenue::FVenue> SFSDSTrackEditor::FindVenue(const FString& Name) const
{
	for (const FSDSVenue::FVenueRef& V : Venues)
	{
		if (V->Name == Name) return V;
	}
	return nullptr;
}

FString SFSDSTrackEditor::NameForVenue(const FString& Name) const
{
	FString Bare = Name;
	if (FindVenue(FSDSVenue::VenueOfTrack(Name)).IsValid())
	{
		Name.Split(FSDSVenue::Sep, nullptr, &Bare);   // drop another venue's prefix
	}
	if (State->Venue.IsEmpty() || Bare.IsEmpty()) return Bare;
	return State->Venue + FSDSVenue::Sep + Bare;
}

void SFSDSTrackEditor::SetVenue(const FString& Name)
{
	if (State->Venue == Name) return;
	State->Venue = Name;
	State->Name = NameForVenue(State->Name);
	if (Canvas)
	{
		Canvas->SetVenue(FindVenue(Name));
		Canvas->FitView();
	}
	if (OpenListBox.IsValid()) OpenListBox->SetContent(BuildOpenList());
	SpecChanged();   // the lot is part of the checks: preview again
}

TSharedRef<SWidget> SFSDSTrackEditor::BuildOpenList()
{
	TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
	int32 N = 0;
	for (const FFSDSMenuTrack& T : Tracks)
	{
		if (!T.bDrawn) continue;
		if (!State->Venue.IsEmpty() && T.Venue != State->Venue) continue;   // on a venue: its tracks
		++N;
		List->AddSlot().AutoHeight().Padding(0, 1)
		[
			SNew(SButton)
			.IsFocusable(false)
			.ContentPadding(FMargin(8.f, 3.f))
			.ButtonStyle(&FSDSTheme::FlatButton())
			.ButtonColorAndOpacity_Lambda([this, Name = T.Name]()
			{
				return FSlateColor(State->Name == Name ? EditorUi::PlainBtn : EditorUi::Off);
			})
			.OnClicked_Lambda([this, T]() { Open(T); return FReply::Handled(); })
			[
				SNew(STextBlock).Text(FText::FromString(T.Name)).Font(EditorUi::EdFont(10, TEXT("Bold")))
				.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
				.ColorAndOpacity_Lambda([this, Name = T.Name]()
				{
					return FSlateColor(State->Name == Name ? EditorUi::Accent : EditorUi::Ink);
				})
			]
		];
	}
	if (N == 0)
	{
		List->AddSlot().AutoHeight()
		[
			SNew(STextBlock).Text(LOCTEXT("NoDrawn", "No drawn tracks yet.")).Font(EditorUi::EdFont(10)).ColorAndOpacity(EditorUi::Muted)
		];
	}
	return SNew(SBox).MaxDesiredHeight(130.f)
		[
			SNew(SScrollBox) + SScrollBox::Slot() [ List ]
		];
}

TSharedRef<SWidget> SFSDSTrackEditor::BuildRight()
{
	TSharedRef<FSDSTrackSpec::FSpec> SpecRef = State->Spec;

	return SNew(SScrollBox)
		+ SScrollBox::Slot()
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SVerticalBox)
				.Visibility_Lambda([this]() { return Venues.Num() > 0 ? EVisibility::Visible : EVisibility::Collapsed; })
				+ SVerticalBox::Slot().AutoHeight() [ EditorUi::Heading(LOCTEXT("VenueH", "LOCATION")) ]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SAssignNew(VenuePicker, SFSDSLocationPicker)
					.NoneLabel(LOCTEXT("NoVenue", "Open floor"))
					.Venues(Venues)
					.Selected_Lambda([this]() { return State->Venue; })
					.OnPicked_Lambda([this](const FString& V) { SetVenue(V); })
				]
			]
			+ SVerticalBox::Slot().AutoHeight() [ EditorUi::Heading(LOCTEXT("OpenH", "OPEN A DRAWN TRACK")) ]
			+ SVerticalBox::Slot().AutoHeight() [ SAssignNew(OpenListBox, SBox) [ BuildOpenList() ] ]
			+ SVerticalBox::Slot().AutoHeight() [ EditorUi::Heading(LOCTEXT("LibraryH", "TEAM LIBRARY")) ]
			+ SVerticalBox::Slot().AutoHeight()
			[
				EditorUi::Button(LOCTEXT("LibraryShow", "Show / refresh"), EditorUi::PlainBtn, [this]() { RefreshLibrary(); },
					TAttribute<bool>::CreateLambda([this]() { return !bLibraryBusy && Client.IsValid(); }))
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SBox).MaxDesiredHeight(130.f)
				[
					SNew(SScrollBox) + SScrollBox::Slot() [ SAssignNew(LibraryBox, SVerticalBox) ]
				]
			]
			+ SVerticalBox::Slot().AutoHeight() [ BuildRandom() ]

			+ SVerticalBox::Slot().AutoHeight() [ EditorUi::Heading(LOCTEXT("TrackH", "TRACK")) ]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0)
				[
					EditorUi::Num<float>(LOCTEXT("Width", "WIDTH (M)"), [SpecRef]() { return SpecRef->Width; },
						[this, SpecRef](float V) { SpecRef->Width = V; SpecChanged(); }, 2.f, 8.f, 0.1f)
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0)
				[
					EditorUi::Num<float>(LOCTEXT("Spacing", "CONE GAP (M)"), [SpecRef]() { return SpecRef->SpacingStraight; },
						[this, SpecRef](float V) { SpecRef->SpacingStraight = V; SpecChanged(); }, 1.f, 10.f, 0.5f)
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					EditorUi::Num<float>(LOCTEXT("CornerMin", "IN CORNERS (M)"), [SpecRef]() { return SpecRef->SpacingCornerMin; },
						[this, SpecRef](float V) { SpecRef->SpacingCornerMin = V; SpecChanged(); }, 0.5f, 5.f, 0.1f)
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
			[
				SNew(STextBlock)
				.Text(LOCTEXT("TrackHint", "Width: between the blue and yellow lines (FS minimum 3 m). Cone gap: between "
					"cones on a straight. In corners: the closest they get, in the tightest corner; the gap shrinks "
					"with the bend down to it."))
				.Font(EditorUi::EdFont(9)).ColorAndOpacity(EditorUi::Muted).AutoWrapText(true)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 8, 0, 0)
			[
				SNew(SCheckBox)
				.IsChecked_Lambda([SpecRef]() { return SpecRef->bClosed ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
				.OnCheckStateChanged_Lambda([this, SpecRef](ECheckBoxState C)
				{
					SpecRef->bClosed = C == ECheckBoxState::Checked;
					SpecChanged();
				})
				[
					SNew(STextBlock).Text(LOCTEXT("Closed", "Closed loop (off: an open track, start to finish gate)"))
					.Font(EditorUi::EdFont(10)).ColorAndOpacity(EditorUi::Ink)
				]
			]

			+ SVerticalBox::Slot().AutoHeight() [ EditorUi::Heading(LOCTEXT("CheckH", "CHECK")) ]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SBorder)
				.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.BorderBackgroundColor(EditorUi::Box)
				.Padding(FMargin(10.f, 8.f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock)
						.Text_Lambda([this]() { return CheckText(); })
						.ColorAndOpacity_Lambda([this]() { return CheckColor(); })
						.Font(EditorUi::EdFont(10)).AutoWrapText(true)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
					[
						SNew(SBox)
						.Visibility_Lambda([this]() { return bBackendKnown && !bBackendUp ? EVisibility::Visible : EVisibility::Collapsed; })
						[
							EditorUi::Button(TAttribute<FText>::CreateLambda([]() { return FFSDSRunnerLink::Get().Using()
									? LOCTEXT("StackTeamJob", "A team job is using this PC") : LOCTEXT("StartStack", "Start the Docker stack"); }), EditorUi::PlainBtn,
								[this]() { OnStartStack.ExecuteIfBound(); Message = TEXT("Starting the stack: the editor connects when the backend is up (a minute or two)."); bMessageError = false; bBackendKnown = false; bDirty = true; },
								TAttribute<bool>::CreateLambda([]() { return !FFSDSRunnerLink::Get().Using(); }))
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
					[
						SAssignNew(IssuesBox, SVerticalBox)
					]
				]
			]

			+ SVerticalBox::Slot().AutoHeight() [ EditorUi::Heading(LOCTEXT("SectionsH", "TEST SECTIONS")) ]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("SectionsHint", "One stretch, by point number: narrower, sparser, missing, wrong-coloured or misplaced cones. "
						"Seed: which cones a section drops or moves; another seed, another pattern."))
					.Font(EditorUi::EdFont(9)).ColorAndOpacity(EditorUi::Muted).AutoWrapText(true)
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(8, 0, 0, 0).VAlign(VAlign_Bottom)
				[
					EditorUi::Num<int32>(LOCTEXT("Seed", "SEED"), [SpecRef]() { return SpecRef->Seed; },
						[this, SpecRef](int32 V) { SpecRef->Seed = FMath::Max(0, V); SpecChanged(); }, 0, 9999, 1, 60.f)
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(8, 0, 0, 0).VAlign(VAlign_Center)
				[
					EditorUi::Button(LOCTEXT("AddSection", "Add"), EditorUi::PlainBtn, [this, SpecRef]()
					{
						const int32 N = SpecRef->Points.Num();
						FSDSTrackSpec::FSection Sec;
						Sec.From = Canvas.IsValid() && Canvas->GetSelected() != INDEX_NONE ? Canvas->GetSelected() : 1;
						Sec.To = SpecRef->bClosed ? FMath::Min(Sec.From + 2, N) : FMath::Min(Sec.From + 2, N - 1);
						Sec.Drop = 0.5f;
						Sec.Side = TEXT("left");
						SpecRef->Sections.Add(Sec);
						RebuildSections();
						SpecChanged();
					}, TAttribute<bool>::CreateLambda([SpecRef]() { return SpecRef->Points.Num() >= 3; }))
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
			[
				SAssignNew(SectionsBox, SVerticalBox)
			]

			+ SVerticalBox::Slot().AutoHeight() [ EditorUi::Heading(LOCTEXT("SaveH", "SAVE")) ]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0, 0, 8, 0)
				[
					SNew(SEditableTextBox)
					.Font(EditorUi::EdFont(11))
					.HintText_Lambda([this]()
					{
						return State->Venue.IsEmpty() ? LOCTEXT("NameHint", "track name, e.g. hairpin_missing_blue")
							: FText::Format(LOCTEXT("NameHintVenue", "track name: saved as {0}__<name>"), FText::FromString(State->Venue));
					})
					.Text_Lambda([this]() { return FText::FromString(State->Name); })
					.OnTextChanged_Lambda([this](const FText& T) { State->Name = T.ToString().TrimStartAndEnd(); OverwriteArmedUntil = 0.0; })
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton)
					.IsFocusable(false)
					.ButtonStyle(&FSDSTheme::FlatButton())
					.ButtonColorAndOpacity(EditorUi::SaveBtn)
					.ContentPadding(FMargin(14.f, 5.f))
					.IsEnabled_Lambda([this]() { return CanSave(); })
					.OnClicked_Lambda([this]()
					{
						Save(FPlatformTime::Seconds() < OverwriteArmedUntil);
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Text_Lambda([this]()
						{
							return bSaving ? LOCTEXT("Saving", "Saving...")
								: FPlatformTime::Seconds() < OverwriteArmedUntil ? LOCTEXT("Replace", "Replace?")
								: LOCTEXT("Save", "Save track");
						})
						.Font(EditorUi::EdFont(11, TEXT("Bold"))).ColorAndOpacity(FLinearColor::White)
					]
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
			[
				SNew(STextBlock)
				.Text(LOCTEXT("ProtectedName", "Built-in and stress_ tracks can't be replaced: save under another name."))
				.Visibility_Lambda([this]() { return FSDSTrackSpec::IsProtectedName(State->Name) ? EVisibility::Visible : EVisibility::Collapsed; })
				.Font(EditorUi::EdFont(9)).ColorAndOpacity(EditorUi::Warn).AutoWrapText(true)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 10, 0, 0)
			[
				SNew(SButton)
				.IsFocusable(false)
				.ButtonStyle(&FSDSTheme::FlatButton())
				.ButtonColorAndOpacity(EditorUi::GoBtn)
				.ContentPadding(FMargin(14.f, 8.f))
				.HAlign(HAlign_Center)
				.IsEnabled_Lambda([this]() { return !State->SavedName.IsEmpty(); })
				.OnClicked_Lambda([this]() { OnTestDrive.ExecuteIfBound(State->SavedName); return FReply::Handled(); })
				[
					SNew(STextBlock)
					.Text_Lambda([this]()
					{
						return State->SavedName.IsEmpty() ? LOCTEXT("TestDriveOff", "Test drive (save first)")
							: FText::Format(LOCTEXT("TestDrive", "Test drive {0}"), FText::FromString(State->SavedName));
					})
					.Font(EditorUi::EdFont(12, TEXT("Bold"))).ColorAndOpacity(FLinearColor::White)
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
			[
				EditorUi::Button(TAttribute<FText>::CreateLambda([this]()
					{
						return ReplaceLibraryName == State->SavedName && FPlatformTime::Seconds() < ReplaceLibraryUntil
							? LOCTEXT("LibraryReplace", "Replace in library?") : LOCTEXT("LibrarySave", "Save to team library");
					}),
					EditorUi::PlainBtn, [this]() { SaveToLibrary(); },
					TAttribute<bool>::CreateLambda([this]()
					{
						return !bLibraryBusy && Client.IsValid() && !State->SavedName.IsEmpty()
							&& !FSDSTrackSpec::IsProtectedName(State->SavedName);
					}))
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 8, 0, 0)
			[
				SNew(STextBlock)
				.Text_Lambda([this]() { return FText::FromString(Message); })
				.Visibility_Lambda([this]() { return Message.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
				.ColorAndOpacity_Lambda([this]() { return FSlateColor(bMessageError ? EditorUi::Bad : EditorUi::Good); })
				.Font(EditorUi::EdFont(10)).AutoWrapText(true)
			]

		];
}

TSharedRef<SWidget> SFSDSTrackEditor::BuildRandom()
{
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight() [ EditorUi::Heading(LOCTEXT("RandomH", "OR START FROM A RANDOM TRACK")) ]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			// The generator's max_bound, n_points and n_regions, named by what
			// they do to the loop (measured over many seeds): the loop spans
			// nearly the whole square, so its side sets the length; more
			// points make it twistier; regions barely matter above ~30.
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0)
			[
				EditorUi::Num<int32>(LOCTEXT("GenMax", "SIZE (M)"), [this]() { return GenMaxBound; },
					[this](int32 V) { GenMaxBound = V; }, 90, 300, 5, 76.f)
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0)
			[
				EditorUi::Num<int32>(LOCTEXT("GenPoints", "BENDS"), [this]() { return GenPoints; },
					[this](int32 V) { GenPoints = V; }, 10, 200, 1, 64.f)
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0)
			[
				EditorUi::Num<int32>(LOCTEXT("GenRegions", "COMPLEXITY"), [this]() { return GenRegions; },
					[this](int32 V) { GenRegions = V; }, 5, 100, 1, 72.f)
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Bottom)
			[
				EditorUi::Button(TAttribute<FText>::CreateLambda([this]()
					{
						return bGenerating ? LOCTEXT("Generating", "Making...") : LOCTEXT("Generate", "Make one");
					}),
					EditorUi::PlainBtn, [this]() { GenerateRandom(); },
					TAttribute<bool>::CreateLambda([this]() { return !bGenerating && Client.IsValid(); }))
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
		[
			SNew(STextBlock)
			.Text(LOCTEXT("RandomHint", "A random closed loop, put on the canvas as a new drawing: move its points, "
				"then save it like any track. Size: the square the loop fills, so it sets the lap length "
				"(about 2.8 m of lap per metre: 140 gives ~390 m; FS allows 200-500 m). Bends: more makes it "
				"twistier (20 gives ~10 bends, 200 ~19). Complexity: below ~30 the loop gets simpler and a bit shorter."))
			.Font(EditorUi::EdFont(9)).ColorAndOpacity(EditorUi::Muted).AutoWrapText(true)
		];
}

void SFSDSTrackEditor::GenerateRandom()
{
	if (bGenerating || !Client.IsValid()) return;
	bGenerating = true;
	Message = TEXT("Making a random track...");
	bMessageError = false;
	const TSharedPtr<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetNumberField(TEXT("n_points"), GenPoints);
	Body->SetNumberField(TEXT("n_regions"), GenRegions);
	Body->SetNumberField(TEXT("max_bound"), GenMaxBound);
	TWeakPtr<SFSDSTrackEditor> Weak = SharedThis(this);
	// Nothing is saved: the backend returns the loop's control points (random_spec.py).
	Client->Post(TEXT("/api/track/random_spec"), Body, [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSTrackEditor> E = Weak.Pin();
		if (!E) return;
		E->bGenerating = false;
		const TSharedPtr<FJsonObject> O = R.Object();
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		TArray<FVector2D> Points;
		if (R.Ok() && O.IsValid() && O->TryGetArrayField(TEXT("points"), Arr))
		{
			for (const TSharedPtr<FJsonValue>& V : *Arr)
			{
				const TArray<TSharedPtr<FJsonValue>>& XY = V->AsArray();
				if (XY.Num() >= 2) Points.Add(FVector2D(XY[0]->AsNumber(), XY[1]->AsNumber()));
			}
		}
		if (Points.Num() < 3)
		{
			FString Err = R.Error;
			if (Err.IsEmpty() && O.IsValid()) O->TryGetStringField(TEXT("error"), Err);
			E->Message = FString::Printf(TEXT("Couldn't make a random track: %s"), Err.IsEmpty() ? TEXT("no reply") : *Err);
			E->bMessageError = true;
			return;
		}
		// A new drawing, on the open floor: a random loop doesn't know any venue's lot.
		const bool bWasOnVenue = !E->State->Venue.IsEmpty();
		if (bWasOnVenue) E->SetVenue(FString());
		*E->State->Spec = FSDSTrackSpec::FSpec();   // in place: the canvas holds the same spec
		E->State->Spec->Points = MoveTemp(Points);
		E->State->Spec->bClosed = true;
		E->State->Name = FString::Printf(TEXT("random_%s"), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")));
		E->State->SavedName.Reset();
		if (E->Canvas) { E->Canvas->ClearSelection(); E->Canvas->FitView(); }
		if (E->OpenListBox.IsValid()) E->OpenListBox->SetContent(E->BuildOpenList());
		E->RebuildSections();
		E->SpecChanged();
		E->Message = FString::Printf(TEXT("A random loop of %d points%s. Not saved yet: edit it, name it, Save track."),
			E->State->Spec->Points.Num(), bWasOnVenue ? TEXT(", on the open floor") : TEXT(""));
		E->bMessageError = false;
	}, 60.f);
}

void SFSDSTrackEditor::RefreshLibrary()
{
	if (!Client.IsValid() || bLibraryBusy) return;
	bLibraryBusy = true;
	LibraryNote = TEXT("Asking the benchweb...");
	RebuildLibrary();
	TWeakPtr<SFSDSTrackEditor> Weak = StaticCastSharedRef<SFSDSTrackEditor>(AsShared());
	Client->Get(TEXT("/api/bench/benchweb/tracks"), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSTrackEditor> E = Weak.Pin();
		if (!E) return;
		E->bLibraryBusy = false;
		E->Library.Reset();
		const TSharedPtr<FJsonObject> O = R.Object();
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (R.Ok() && O.IsValid() && O->TryGetArrayField(TEXT("tracks"), Arr))
		{
			for (const TSharedPtr<FJsonValue>& V : *Arr)
			{
				const TSharedPtr<FJsonObject>* T = nullptr;
				FString Name, Author;
				if (V->TryGetObject(T) && (*T)->TryGetStringField(TEXT("name"), Name))
				{
					(*T)->TryGetStringField(TEXT("author"), Author);
					E->Library.Emplace(Name, Author);
				}
			}
			E->LibraryNote = E->Library.Num() ? FString() : FString(TEXT("The library is empty."));
		}
		// a read needs no API key: 401 is the benchweb sign-in
		else if (R.Code == 401) E->LibraryNote = TEXT("Sign in to the benchweb on the Launch page first.");
		else if (R.Code == 404) E->LibraryNote = TEXT("This backend has no track library yet: rebuild it.");
		else E->LibraryNote = R.Error;
		E->RebuildLibrary();
	}, 30.f);
}

void SFSDSTrackEditor::RebuildLibrary()
{
	if (!LibraryBox.IsValid()) return;
	LibraryBox->ClearChildren();
	if (!LibraryNote.IsEmpty())
	{
		LibraryBox->AddSlot().AutoHeight()
		[
			SNew(STextBlock).Text(FText::FromString(LibraryNote)).Font(EditorUi::EdFont(10)).ColorAndOpacity(EditorUi::Muted).AutoWrapText(true)
		];
	}
	for (const TPair<FString, FString>& T : Library)
	{
		LibraryBox->AddSlot().AutoHeight().Padding(0, 1)
		[
			SNew(SButton)
			.IsFocusable(false)
			.ContentPadding(FMargin(8.f, 3.f))
			.ButtonStyle(&FSDSTheme::FlatButton())
			.ButtonColorAndOpacity(EditorUi::Off)
			.OnClicked_Lambda([this, Name = T.Key]() { OpenFromLibrary(Name); return FReply::Handled(); })
			[
				SNew(STextBlock)
				.Text(FText::FromString(T.Value.IsEmpty() ? T.Key : FString::Printf(TEXT("%s  (%s)"), *T.Key, *T.Value)))
				.Font(EditorUi::EdFont(10, TEXT("Bold"))).ColorAndOpacity(EditorUi::Ink)
				.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
			]
		];
	}
}

void SFSDSTrackEditor::OpenFromLibrary(const FString& Name)
{
	if (!Client.IsValid() || bLibraryBusy) return;
	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetBoolField(TEXT("overwrite"), ReplaceLocalName == Name && FPlatformTime::Seconds() < ReplaceLocalUntil);
	ReplaceLocalName.Reset();
	bLibraryBusy = true;
	TWeakPtr<SFSDSTrackEditor> Weak = StaticCastSharedRef<SFSDSTrackEditor>(AsShared());
	Client->Post(FString::Printf(TEXT("/api/bench/benchweb/tracks/%s/open"), *FFSDSMissionControlClient::EncodeSegment(Name)), Body,
		[Weak, Name](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSTrackEditor> E = Weak.Pin();
		if (!E) return;
		E->bLibraryBusy = false;
		E->bMessageError = !R.Ok();
		if (R.Code == 409)
		{
			E->ReplaceLocalName = Name;
			E->ReplaceLocalUntil = FPlatformTime::Seconds() + EditorUi::ArmS;
			E->Message = FString::Printf(TEXT("You have another %s here: click it again to replace yours."), *Name);
			return;
		}
		if (!R.Ok())
		{
			E->Message = FString::Printf(TEXT("Not opened: %s"), *R.Error);
			return;
		}
		bool bDrawn = false;
		if (const TSharedPtr<FJsonObject> O = R.Object()) O->TryGetBoolField(TEXT("drawn"), bDrawn);
		E->OnSaved.ExecuteIfBound();   // the menu reads the tracks folders again, into Tracks
		const FFSDSMenuTrack* Found = E->Tracks.FindByPredicate([&Name](const FFSDSMenuTrack& T) { return T.Name == Name; });
		if (bDrawn && Found)
		{
			E->Open(FFSDSMenuTrack(*Found));   // a copy: Open rebuilds lists
			return;
		}
		E->Message = FString::Printf(TEXT("%s is in your tracks now. It has no drawing, so it can't be edited here: load it from the Drive page."), *Name);
	}, 30.f);
}

void SFSDSTrackEditor::SaveToLibrary()
{
	if (!Client.IsValid() || State->SavedName.IsEmpty() || bLibraryBusy) return;
	const FString Name = State->SavedName;
	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetBoolField(TEXT("replace"), ReplaceLibraryName == Name && FPlatformTime::Seconds() < ReplaceLibraryUntil);
	ReplaceLibraryName.Reset();
	bLibraryBusy = true;
	TWeakPtr<SFSDSTrackEditor> Weak = StaticCastSharedRef<SFSDSTrackEditor>(AsShared());
	Client->Post(FString::Printf(TEXT("/api/bench/benchweb/tracks/%s/save"), *FFSDSMissionControlClient::EncodeSegment(Name)), Body,
		[Weak, Name](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSTrackEditor> E = Weak.Pin();
		if (!E) return;
		E->bLibraryBusy = false;
		E->bMessageError = !R.Ok();
		if (R.Ok())
		{
			E->Message = FString::Printf(TEXT("%s is in the team library."), *Name);
			E->RefreshLibrary();
			return;
		}
		if (R.Code == 409)
		{
			E->ReplaceLibraryName = Name;
			E->ReplaceLibraryUntil = FPlatformTime::Seconds() + EditorUi::ArmS;
		}
		// the backend's own words for a benchweb sign-in; a bare 401 is its API key
		FString Why;
		if (const TSharedPtr<FJsonObject> O = R.Object()) O->TryGetStringField(TEXT("detail"), Why);
		E->Message = FString::Printf(TEXT("Not saved to the library: %s"), Why.IsEmpty() ? *R.Error : *Why);
	}, 30.f);
}

void SFSDSTrackEditor::RebuildSections()
{
	if (!SectionsBox.IsValid()) return;
	SectionsBox->ClearChildren();
	TSharedRef<FSDSTrackSpec::FSpec> SpecRef = State->Spec;

	for (int32 k = 0; k < SpecRef->Sections.Num(); ++k)
	{
		// Every accessor checks the index: a section can go away under it.
		auto Sec = [SpecRef, k]() -> FSDSTrackSpec::FSection* { return SpecRef->Sections.IsValidIndex(k) ? &SpecRef->Sections[k] : nullptr; };
		auto Cycle = [this, Sec](const TArray<FString>& Options, FString FSDSTrackSpec::FSection::* Field, const FText& Label)
		{
			return SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock).Text(Label).Font(EditorUi::EdFont(8, TEXT("Bold"))).ColorAndOpacity(EditorUi::Muted)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 0)
				[
					SNew(SButton)
					.IsFocusable(false)
					.ButtonStyle(&FSDSTheme::FlatButton())
					.ButtonColorAndOpacity(EditorUi::PlainBtn)
					.ContentPadding(FMargin(8.f, 3.f))
					.OnClicked_Lambda([this, Sec, Options, Field]()
					{
						if (FSDSTrackSpec::FSection* S = Sec())
						{
							const int32 i = Options.IndexOfByKey(S->*Field);
							S->*Field = Options[(i + 1) % Options.Num()];
							SpecChanged();
						}
						return FReply::Handled();
					})
					[
						SNew(STextBlock).Font(EditorUi::EdFont(10, TEXT("Bold"))).ColorAndOpacity(FLinearColor::White)
						.Text_Lambda([Sec, Field]()
						{
							const FSDSTrackSpec::FSection* S = Sec();
							const FString V = S ? S->*Field : FString();
							return FText::FromString(V.IsEmpty() ? TEXT("-") : V);
						})
					]
				];
		};

		SectionsBox->AddSlot().AutoHeight().Padding(0, 0, 0, 6)
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(EditorUi::Box)
			.Padding(FMargin(8.f, 6.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
					[
						EditorUi::Num<int32>(LOCTEXT("From", "FROM"), [Sec]() { return Sec() ? Sec()->From : 0; },
							[this, Sec](int32 V) { if (Sec()) { Sec()->From = V; SpecChanged(); } }, 0, 499, 1, 52.f)
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
					[
						EditorUi::Num<int32>(LOCTEXT("To", "TO"), [Sec]() { return Sec() ? Sec()->To : 0; },
							[this, Sec](int32 V) { if (Sec()) { Sec()->To = V; SpecChanged(); } }, 0, 499, 1, 52.f)
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
					[
						EditorUi::OptNum(LOCTEXT("SWidth", "WIDTH"), [Sec]() { return Sec() ? Sec()->Width : TOptional<float>(); },
							[this, Sec](TOptional<float> V) { if (Sec()) { Sec()->Width = V; SpecChanged(); } })
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
					[
						EditorUi::OptNum(LOCTEXT("SSpacing", "SPACING"), [Sec]() { return Sec() ? Sec()->Spacing : TOptional<float>(); },
							[this, Sec](TOptional<float> V) { if (Sec()) { Sec()->Spacing = V; SpecChanged(); } })
					]
					+ SHorizontalBox::Slot().FillWidth(1.f).HAlign(HAlign_Right).VAlign(VAlign_Bottom)
					[
						EditorUi::Button(LOCTEXT("Remove", "Remove"), EditorUi::PlainBtn, [this, SpecRef, k]()
						{
							if (SpecRef->Sections.IsValidIndex(k)) SpecRef->Sections.RemoveAt(k);
							RebuildSections();
							SpecChanged();
						})
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
					[
						EditorUi::Num<float>(LOCTEXT("Drop", "DROP 0-1"), [Sec]() { return Sec() ? Sec()->Drop : 0.f; },
							[this, Sec](float V) { if (Sec()) { Sec()->Drop = V; SpecChanged(); } }, 0.f, 1.f, 0.1f, 64.f)
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
					[
						EditorUi::Num<float>(LOCTEXT("Jitter", "JITTER (M)"), [Sec]() { return Sec() ? Sec()->Jitter : 0.f; },
							[this, Sec](float V) { if (Sec()) { Sec()->Jitter = V; SpecChanged(); } }, 0.f, 2.f, 0.1f, 64.f)
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
					[
						Cycle({ TEXT("both"), TEXT("left"), TEXT("right") }, &FSDSTrackSpec::FSection::Side, LOCTEXT("Side", "SIDE"))
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						Cycle({ TEXT(""), TEXT("swap"), TEXT("blue"), TEXT("yellow"), TEXT("small_orange") },
							&FSDSTrackSpec::FSection::Recolor, LOCTEXT("Colours", "COLOURS"))
					]
				]
			]
		];
	}
}

// ---------------------------------------------------------------------------
// Behaviour

void SFSDSTrackEditor::SpecChanged()
{
	bDirty = true;
	ChangedAt = FPlatformTime::Seconds();
	State->SavedName.Reset();   // what's drawn is no longer what was saved
	OverwriteArmedUntil = 0.0;
	if (!State->Spec->Enough())
	{
		Preview.Reset();
		PreviewError.Reset();
		if (Canvas) Canvas->SetPreview(nullptr);
		if (IssuesBox) IssuesBox->ClearChildren();
	}
}

EActiveTimerReturnType SFSDSTrackEditor::Poll(double, float)
{
	if (bDirty && !bInFlight && FPlatformTime::Seconds() - ChangedAt >= EditorUi::DebounceS)
	{
		RequestPreview();
	}
	return EActiveTimerReturnType::Continue;
}

void SFSDSTrackEditor::RequestPreview()
{
	bDirty = false;
	if (!Client.IsValid() || !State->Spec->Enough()) return;

	TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetObjectField(TEXT("spec"), FSDSTrackSpec::ToJson(*State->Spec));
	if (!State->Venue.IsEmpty()) Body->SetStringField(TEXT("venue"), State->Venue);
	bInFlight = true;
	TWeakPtr<SFSDSTrackEditor> Weak = StaticCastSharedRef<SFSDSTrackEditor>(AsShared());
	Client->Post(TEXT("/api/track/preview_spec"), Body, [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSTrackEditor> E = Weak.Pin();
		if (!E) return;
		E->bInFlight = false;
		E->bBackendKnown = true;
		E->bBackendUp = R.Reached();
		if (E->bDirty || !E->State->Spec->Enough()) return;   // stale: a newer one is coming

		TSharedPtr<FSDSTrackSpec::FPreview> P = MakeShared<FSDSTrackSpec::FPreview>();
		if (R.Reached() && FSDSTrackSpec::ParsePreview(R.Object(), *P))
		{
			E->Preview = P;
			E->PreviewError.Reset();
		}
		else
		{
			E->Preview.Reset();
			FString Err = R.Error;
			if (const TSharedPtr<FJsonObject> O = R.Object()) O->TryGetStringField(TEXT("error"), Err);
			E->PreviewError = R.Reached() ? Err : FString();
		}
		if (E->Canvas) E->Canvas->SetPreview(E->Preview);

		// The issues, errors first.
		if (E->IssuesBox)
		{
			E->IssuesBox->ClearChildren();
			if (E->Preview)
			{
				for (int32 Pass = 0; Pass < 2; ++Pass)
				{
					for (const FSDSTrackSpec::FIssue& I : E->Preview->Issues)
					{
						if (I.bError != (Pass == 0)) continue;
						FString Line = FString::Printf(TEXT("%s  %s"), I.bError ? TEXT("ERROR") : TEXT("RULE"), *I.Message);
						if (I.S.IsSet()) Line += FString::Printf(TEXT(" (%.0f m in)"), *I.S);
						E->IssuesBox->AddSlot().AutoHeight().Padding(0, 2)
						[
							SNew(STextBlock).Text(FText::FromString(Line)).Font(EditorUi::EdFont(9)).AutoWrapText(true)
							.ColorAndOpacity(I.bError ? EditorUi::Bad : EditorUi::Warn)
						];
					}
				}
			}
		}
	}, 10.f);
}

FText SFSDSTrackEditor::CheckText() const
{
	if (bBackendKnown && !bBackendUp)
	{
		return LOCTEXT("NoBackend", "Mission Control's backend isn't running. The editor needs it: it builds the cones and checks "
			"the rules with the track creator (tools/envgen).");
	}
	const FSDSTrackSpec::FSpec& S = *State->Spec;
	if (!S.Enough())
	{
		return FText::Format(LOCTEXT("Enough", "Add at least {0} points."), FText::AsNumber(S.bClosed ? 3 : 2));
	}
	if (!PreviewError.IsEmpty()) return FText::FromString(PreviewError);
	if (!Preview.IsValid()) return LOCTEXT("Building", "Building...");
	FString T = FString::Printf(TEXT("%.0f m   %d blue   %d yellow   %d orange"), Preview->LengthM, Preview->Blue, Preview->Yellow, Preview->Orange);
	if (Preview->Issues.Num() == 0) T += TEXT("\nMeets the FS layout rules.");
	return FText::FromString(T);
}

FSlateColor SFSDSTrackEditor::CheckColor() const
{
	if ((bBackendKnown && !bBackendUp) || !PreviewError.IsEmpty()) return EditorUi::Bad;
	if (Preview.IsValid() && Preview->Issues.Num() == 0) return EditorUi::Good;
	return EditorUi::Muted;
}

bool SFSDSTrackEditor::CanSave() const
{
	return !bSaving && bBackendUp && Preview.IsValid() && Preview->NumErrors() == 0 && !bDirty && !bInFlight
		&& !State->Name.IsEmpty() && !FSDSTrackSpec::IsProtectedName(State->Name);
}

void SFSDSTrackEditor::Save(bool bOverwrite)
{
	if (!Client.IsValid() || State->Name.IsEmpty()) return;
	State->Name = NameForVenue(State->Name);   // a venue track is saved as <venue>__<name>
	TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetStringField(TEXT("name"), State->Name);
	Body->SetObjectField(TEXT("spec"), FSDSTrackSpec::ToJson(*State->Spec));
	Body->SetBoolField(TEXT("overwrite"), bOverwrite);
	bSaving = true;
	OverwriteArmedUntil = 0.0;
	const FString Name = State->Name;

	TWeakPtr<SFSDSTrackEditor> Weak = StaticCastSharedRef<SFSDSTrackEditor>(AsShared());
	Client->Post(TEXT("/api/track/create"), Body, [Weak, Name](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSTrackEditor> E = Weak.Pin();
		if (!E) return;
		E->bSaving = false;
		const TSharedPtr<FJsonObject> O = R.Object();
		FString Err = R.Error;
		if (O.IsValid()) O->TryGetStringField(TEXT("error"), Err);

		if (R.Code == 409)
		{
			E->OverwriteArmedUntil = FPlatformTime::Seconds() + EditorUi::ArmS;
			E->Message = FString::Printf(TEXT("%s.csv already exists: press Replace? to overwrite it."), *Name);
			E->bMessageError = true;
			return;
		}
		if (R.Code == 401 || R.Code == 403)
		{
			E->Message = TEXT("The backend wants an API key: set MissionControl.ApiKey in settings.json (or IFSSIM_MC_API_KEY).");
			E->bMessageError = true;
			return;
		}
		if (!R.Ok())
		{
			E->Message = FString::Printf(TEXT("Not saved: %s"), *Err);
			E->bMessageError = true;
			return;
		}
		double Cones = 0, Len = 0;
		FString File = Name + TEXT(".csv");
		if (O.IsValid())
		{
			O->TryGetNumberField(TEXT("cones"), Cones);
			O->TryGetNumberField(TEXT("length_m"), Len);
			O->TryGetStringField(TEXT("name"), File);
		}
		E->State->SavedName = FPaths::GetBaseFilename(File);
		FString VenueName;
		const TSharedPtr<const FSDSVenue::FVenue> V = O.IsValid() && O->TryGetStringField(TEXT("venue"), VenueName)
			? E->FindVenue(VenueName) : nullptr;
		E->Message = V.IsValid()
			? FString::Printf(TEXT("Saved %s: %d cones, %.0f m, with %s's %d objects around it."), *File, (int32)Cones, Len, *V->Title, V->Props.Num())
			: FString::Printf(TEXT("Saved %s: %d cones, %.0f m."), *File, (int32)Cones, Len);
		E->bMessageError = false;
		E->OnSaved.ExecuteIfBound();
	}, 20.f);
}

void SFSDSTrackEditor::Open(const FFSDSMenuTrack& Track)
{
	const FString SpecPath = FPaths::Combine(FPaths::GetPath(Track.Path), Track.Name + TEXT(".track.json"));
	FSDSTrackSpec::FSpec Loaded;
	if (!FSDSTrackSpec::LoadFile(SpecPath, Loaded))
	{
		Message = FString::Printf(TEXT("Couldn't read %s."), *SpecPath);
		bMessageError = true;
		return;
	}
	*State->Spec = MoveTemp(Loaded);   // in place: the canvas holds the same spec
	State->Venue = Track.Venue;
	if (Canvas) Canvas->SetVenue(FindVenue(Track.Venue));
	if (OpenListBox.IsValid()) OpenListBox->SetContent(BuildOpenList());
	const bool bProtected = FSDSTrackSpec::IsProtectedName(Track.Name);
	// A stress or built-in track opens as a template: its changes go to a copy.
	State->Name = bProtected ? FSDSTrackSpec::CopyName(Track.Name) : Track.Name;
	if (Canvas) { Canvas->ClearSelection(); Canvas->FitView(); }
	RebuildSections();
	SpecChanged();
	State->SavedName = Track.Name;     // as on disk: it can be test driven at once
	Message = bProtected
		? FString::Printf(TEXT("Opened %s. It's a reference track: your changes save as %s."), *Track.Name, *State->Name)
		: FString::Printf(TEXT("Opened %s."), *Track.Name);
	bMessageError = false;
}

void SFSDSTrackEditor::NewTrack()
{
	*State->Spec = FSDSTrackSpec::FSpec();
	State->Name.Reset();
	if (Canvas) { Canvas->ClearSelection(); Canvas->FitView(); }
	RebuildSections();
	SpecChanged();
	Message.Reset();
}

#undef LOCTEXT_NAMESPACE
