#include "UI/SFSDSBagsPage.h"
#include "UI/FSDSTheme.h"

#include "UI/FSDSStackStarter.h"
#include "UI/FSDSMissionControlClient.h"

#include "Dom/JsonObject.h"
#include "GenericPlatform/GenericPlatformHttp.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "FSDSBagsPage"

// Always qualified: the UI files share unity blobs.
namespace BagsUi
{
	const FLinearColor Accent = FSDSTheme::Gold;
	const FLinearColor Ink = FSDSTheme::Ink;
	const FLinearColor Muted = FSDSTheme::Muted;
	const FLinearColor Bad = FSDSTheme::Bad;
	const FLinearColor PlainBtn = FSDSTheme::PlainBtn;
	const FLinearColor GoBtn = FSDSTheme::GoBtn;
	const FLinearColor Card = FSDSTheme::Card;

	FSlateFontInfo Font(int32 Size, const TCHAR* Weight = TEXT("Regular"))
	{
		return FSDSTheme::Font(Size, Weight);
	}

	TSharedRef<SWidget> Button(TAttribute<FText> Label, FLinearColor Color, TFunction<void()> OnClick, TAttribute<bool> Enabled = true)
	{
		return SNew(SButton)
			.IsFocusable(false)
			.ButtonStyle(&FSDSTheme::FlatButton())
			.ButtonColorAndOpacity(Color)
			.ContentPadding(FMargin(10.f, 4.f))
			.HAlign(HAlign_Center)
			.IsEnabled(Enabled)
			.OnClicked_Lambda([OnClick]() { OnClick(); return FReply::Handled(); })
			[
				SNew(STextBlock).Text(Label).Font(Font(10, TEXT("Bold"))).ColorAndOpacity(FLinearColor::White)
			];
	}

	int64 DirBytes(const FString& Dir)
	{
		int64 Total = 0;
		IFileManager::Get().IterateDirectoryStatRecursively(*Dir, [&Total](const TCHAR*, const FFileStatData& S)
		{
			if (!S.bIsDirectory && S.FileSize > 0) Total += S.FileSize;
			return true;
		});
		return Total;
	}
}

void SFSDSBagsPage::Construct(const FArguments& InArgs)
{
	IsActive = InArgs._IsActive;
	OnReplay = InArgs._OnReplay;
	Client = InArgs._Client;
	Note = InArgs._Note;
	bNoteError = InArgs._NoteError;

	ChildSlot
	[
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(STextBlock).Text(LOCTEXT("Title", "Bags from autonomous drives"))
				.Font(BagsUi::Font(20, TEXT("Title"))).ColorAndOpacity(BagsUi::Ink)
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 4, 0)
			[
				BagsUi::Button(LOCTEXT("Open", "Open the folder"), BagsUi::PlainBtn, []()
				{
					const FString Dir = BagsDir();
					if (!Dir.IsEmpty())
					{
						IFileManager::Get().MakeDirectory(*Dir, true);
						FPlatformProcess::ExploreFolder(*Dir);
					}
				})
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				BagsUi::Button(LOCTEXT("Refresh", "Refresh"), BagsUi::PlainBtn, [this]() { Rescan(); })
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 10)
		[
			SNew(STextBlock)
			.Text(LOCTEXT("Hint", "Replay the drives you recorded, or make the copy the real car's test stand plays."))
			.ToolTipText(LOCTEXT("HintMore", "Runs recorded with Record a bag (Drive, Autonomous), as the backend copies them out of "
				"the stack when the run stops. Replay puts the car back on the bag's track and moves it as it drove; the "
				"pipeline view shows what the pipeline saw at each moment. Esc stops the replay. Car copy makes the "
				"LiDAR+IMU bag the real car replays on its test stand (tools/lift_to_car.sh), about a minute a lap."))
			.Font(BagsUi::Font(10)).ColorAndOpacity(BagsUi::Muted).AutoWrapText(true)
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
		[
			SNew(STextBlock)
			.Text_Lambda([this]() { return FText::FromString(Note); })
			.Visibility_Lambda([this]() { return Note.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
			.ColorAndOpacity_Lambda([this]() { return FSlateColor(bNoteError ? BagsUi::Bad : BagsUi::Accent); })
			.Font(BagsUi::Font(11, TEXT("Bold"))).AutoWrapText(true)
		]
		+ SVerticalBox::Slot().FillHeight(1.f)
		[
			SNew(SScrollBox)
			+ SScrollBox::Slot() [ SAssignNew(List, SVerticalBox) ]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(STextBlock)
			.Text_Lambda([this]() { return FText::FromString(Status); })
			.ColorAndOpacity_Lambda([this]() { return FSlateColor(bStatusError ? BagsUi::Bad : BagsUi::Muted); })
			.Font(BagsUi::Font(10)).AutoWrapText(true)
		]
	];

	RegisterActiveTimer(0.5f, FWidgetActiveTimerDelegate::CreateSP(this, &SFSDSBagsPage::Poll));
}

FString SFSDSBagsPage::BagsDir()
{
	const FString Repo = FFSDSStackStarter::FindComposeDir();
	return Repo.IsEmpty() ? FString() : FPaths::Combine(Repo, TEXT("bags"));
}

bool SFSDSBagsPage::ParseName(const FString& Name, FBag& Out)
{
	// <event>_<track>_<YYYYMMDD>_<HHMMSS> (bag_recorder.compose_bag_name); the
	// track may hold underscores, the event doesn't.
	TArray<FString> Parts;
	Name.ParseIntoArray(Parts, TEXT("_"));
	if (Parts.Num() < 4) return false;
	const FString& Date = Parts[Parts.Num() - 2];
	const FString& Time = Parts[Parts.Num() - 1];
	if (Date.Len() != 8 || Time.Len() != 6 || !Date.IsNumeric() || !Time.IsNumeric()) return false;
	Out.Name = Name;
	Out.Event = Parts[0];
	Out.Track = FString::Join(TArrayView<const FString>(Parts).Slice(1, Parts.Num() - 3), TEXT("_"));
	Out.bHasWhen = FDateTime::Parse(FString::Printf(TEXT("%s-%s-%s %s:%s:%s"),
		*Date.Left(4), *Date.Mid(4, 2), *Date.Right(2), *Time.Left(2), *Time.Mid(2, 2), *Time.Right(2)), Out.When);
	return !Out.Track.IsEmpty();
}

FString SFSDSBagsPage::SizeText(int64 Bytes)
{
	return Bytes >= (int64)1 << 30 ? FString::Printf(TEXT("%.1f GB"), Bytes / double((int64)1 << 30))
		: FString::Printf(TEXT("%.0f MB"), Bytes / double(1 << 20));
}

EActiveTimerReturnType SFSDSBagsPage::Poll(double Now, float Dt)
{
	// Hidden in the menu's switcher, this timer doesn't run at all, so it never saw
	// the page go: after a gap it is being shown again, and reads everything anew.
	const double Polled = FPlatformTime::Seconds();
	if (Polled - LastPolled > 1.0) bWasActive = false;
	LastPolled = Polled;
	const bool bActive = IsActive.Get(true);
	if (bActive && !bWasActive) Rescan();
	bWasActive = bActive;
	if (CarCopyMaking.Num() > 0 && FPlatformTime::Seconds() >= NextCarPoll)
	{
		NextCarPoll = FPlatformTime::Seconds() + 3.0;
		PollCarCopies();
	}
	return EActiveTimerReturnType::Continue;
}

void SFSDSBagsPage::MakeCarCopy(const FString& Name)
{
	if (!Client.IsValid() || CarCopyMaking.Contains(Name)) return;
	CarCopyMaking.Add(Name);
	NextCarPoll = FPlatformTime::Seconds() + 3.0;
	Status = FString::Printf(TEXT("Making the car copy of %s (about a minute a lap)..."), *Name);
	bStatusError = false;
	TWeakPtr<SFSDSBagsPage> Weak = SharedThis(this);
	Client->Post(FString::Printf(TEXT("/api/bags/%s/car_parity"), *FGenericPlatformHttp::UrlEncode(Name)),
		MakeShared<FJsonObject>(), [Weak, Name](const FFSDSMcReply& R)
		{
			TSharedPtr<SFSDSBagsPage> Self = Weak.Pin();
			if (!Self.IsValid() || R.Ok()) return;
			Self->CarCopyMaking.Remove(Name);
			Self->Status = FString::Printf(TEXT("Couldn't start the car copy of %s: %s"), *Name,
				R.Reached() ? *R.Error : TEXT("Mission Control's backend isn't running (START brings it up)."));
			Self->bStatusError = true;
		});
}

void SFSDSBagsPage::PollCarCopies()
{
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSBagsPage> Weak = SharedThis(this);
	for (const FString& Name : CarCopyMaking.Array())
	{
		Client->Get(FString::Printf(TEXT("/api/bags/%s/car_parity"), *FGenericPlatformHttp::UrlEncode(Name)),
			[Weak, Name](const FFSDSMcReply& R)
			{
				TSharedPtr<SFSDSBagsPage> Self = Weak.Pin();
				const TSharedPtr<FJsonObject> O = R.Object();
				if (!Self.IsValid() || !O.IsValid()) return;   // no answer: try again next poll
				const FString State = O->GetStringField(TEXT("state"));
				if (State == TEXT("making")) return;
				Self->CarCopyMaking.Remove(Name);
				Self->Rescan();
				if (State == TEXT("done"))
				{
					Self->Status = FString::Printf(TEXT("Car copy of %s ready: %s_carparity in the bags folder."), *Name, *Name);
					Self->bStatusError = false;
				}
				else
				{
					// "none" too: the backend restarted and forgot it.
					Self->Status = FString::Printf(TEXT("The car copy of %s didn't finish: %s"), *Name,
						State.StartsWith(TEXT("error: ")) ? *State.Mid(7) : TEXT("the backend lost track of it, try again."));
					Self->bStatusError = true;
				}
			});
	}
}

void SFSDSBagsPage::Rescan()
{
	Bags.Reset();
	const FString Dir = BagsDir();
	if (Dir.IsEmpty())
	{
		Status = TEXT("The IFSSIM repo isn't set: START once to set it up.");
		bStatusError = true;
		Rebuild();
		return;
	}
	TArray<FString> Names;
	IFileManager::Get().FindFiles(Names, *FPaths::Combine(Dir, TEXT("*")), false, true);
	for (const FString& N : Names)
	{
		if (N.EndsWith(TEXT("_carparity"))) continue;   // the LiDAR+IMU copy goes with its bag
		if (N.StartsWith(TEXT("."))) continue;          // .<bag>.partial: the backend is still copying it out
		FBag B;
		if (!ParseName(N, B)) continue;
		B.Dir = FPaths::Combine(Dir, N);
		B.bComplete = FPaths::FileExists(FPaths::Combine(B.Dir, TEXT("metadata.yaml")));
		B.bHasCarCopy = FPaths::FileExists(FPaths::Combine(B.Dir + TEXT("_carparity"), TEXT("metadata.yaml")));
		B.Bytes = BagsUi::DirBytes(B.Dir) + BagsUi::DirBytes(B.Dir + TEXT("_carparity"));
		Bags.Add(MoveTemp(B));
	}
	Bags.Sort([](const FBag& A, const FBag& B) { return A.Name.Right(15) > B.Name.Right(15); });   // newest first
	int64 Total = 0;
	for (const FBag& B : Bags) Total += B.Bytes;
	Status = Bags.Num() == 0 ? FString::Printf(TEXT("No bags in %s yet."), *FPaths::ConvertRelativePathToFull(Dir))
		: FString::Printf(TEXT("%d bags, %s in %s"), Bags.Num(), *SizeText(Total), *FPaths::ConvertRelativePathToFull(Dir));
	bStatusError = false;
	Rebuild();
}

void SFSDSBagsPage::Rebuild()
{
	if (!List.IsValid()) return;
	List->ClearChildren();
	for (const FBag& B : Bags)
	{
		const FString When = B.bHasWhen ? B.When.ToString(TEXT("%Y-%m-%d %H:%M")) : FString();
		const FString Meta = FString::Printf(TEXT("%s  ·  %s  ·  %s%s%s"), *B.Event, *When, *SizeText(B.Bytes),
			B.bHasCarCopy ? TEXT("  ·  car copy") : TEXT(""),
			B.bComplete ? TEXT("") : TEXT("  ·  still being copied out, or cut short"));
		List->AddSlot().AutoHeight().Padding(0, 0, 0, 6)
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(BagsUi::Card)
			.Padding(FMargin(12.f, 8.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock).Text(FText::FromString(B.Track)).Font(BagsUi::Font(12, TEXT("Bold"))).ColorAndOpacity(BagsUi::Ink)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 0)
					[
						SNew(STextBlock).Text(FText::FromString(Meta)).Font(BagsUi::Font(10)).ColorAndOpacity(BagsUi::Muted)
					]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
				[
					BagsUi::Button(LOCTEXT("Replay", "Replay in the sim"), BagsUi::GoBtn,
						[this, Dir = B.Dir, Track = B.Track]() { OnReplay.ExecuteIfBound(Dir, Track); },
						B.bComplete)
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
				[
					SNew(SBox)
					.Visibility(B.bComplete && !B.bHasCarCopy ? EVisibility::Visible : EVisibility::Collapsed)
					[
						BagsUi::Button(TAttribute<FText>::CreateLambda([this, Name = B.Name]()
							{
								return CarCopyMaking.Contains(Name) ? LOCTEXT("CarCopyMaking", "Making the car copy...")
									: LOCTEXT("CarCopy", "Car copy");
							}),
							BagsUi::PlainBtn, [this, Name = B.Name]() { MakeCarCopy(Name); },
							TAttribute<bool>::CreateLambda([this, Name = B.Name]()
							{
								return Client.IsValid() && !CarCopyMaking.Contains(Name);
							}))
					]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					BagsUi::Button(TAttribute<FText>::CreateLambda([this, Name = B.Name]()
						{
							return FPlatformTime::Seconds() < DeleteArmedUntil && DeleteArmedFor == Name
								? LOCTEXT("DeleteSure", "Click again to delete") : LOCTEXT("Delete", "Delete");
						}),
						BagsUi::PlainBtn, [this, Name = B.Name, Dir = B.Dir]()
						{
							if (FPlatformTime::Seconds() >= DeleteArmedUntil || DeleteArmedFor != Name)
							{
								DeleteArmedFor = Name;
								DeleteArmedUntil = FPlatformTime::Seconds() + 4.0;
								return;
							}
							DeleteArmedUntil = 0.0;
							DeleteBag(Name, Dir);
						})
				]
			]
		];
	}
}

void SFSDSBagsPage::DeleteBag(const FString& Name, const FString& Dir)
{
	auto ByHand = [Dir]()
	{
		IFileManager::Get().DeleteDirectory(*Dir, false, true);
		IFileManager::Get().DeleteDirectory(*(Dir + TEXT("_carparity")), false, true);
	};
	if (!Client.IsValid())
	{
		ByHand();
		Deleted(Name, Dir, TEXT("its files may belong to root, and there is no Mission Control backend to delete them"));
		return;
	}
	Status = FString::Printf(TEXT("Deleting %s..."), *Name);
	bStatusError = false;
	TWeakPtr<SFSDSBagsPage> Weak = SharedThis(this);
	Client->Delete(FString::Printf(TEXT("/api/bags/%s"), *FFSDSMissionControlClient::EncodeSegment(Name)),
		[Weak, Name, Dir, ByHand](const FFSDSMcReply& R)
		{
			TSharedPtr<SFSDSBagsPage> P = Weak.Pin();
			if (!P) return;
			FString Why = R.Error;
			// No backend, or one without this (404, 405), or whose bags folder
			// is another: delete it here. A refusal (still being written) stands.
			if (!R.Reached() || R.Code == 404 || R.Code == 405)
			{
				ByHand();
				Why = !R.Reached()
					? TEXT("its files may belong to root, and Mission Control's backend, which deletes them, isn't running: start the stack, then Delete again")
					: TEXT("the backend can't delete it: Settings, Rebuild pipeline, to update it, then Delete again");
			}
			P->Deleted(Name, Dir, Why);
		});
}

void SFSDSBagsPage::Deleted(const FString& Name, const FString& Dir, const FString& Why)
{
	Rescan();
	if (IFileManager::Get().DirectoryExists(*Dir))
	{
		Status = FString::Printf(TEXT("Couldn't delete %s: %s."), *Name, Why.IsEmpty() ? TEXT("is it open somewhere?") : *Why);
		bStatusError = true;
	}
}

#undef LOCTEXT_NAMESPACE
