#include "UI/SFSDSJobsPage.h"

#include "UI/FSDSMissionControlClient.h"
#include "UI/FSDSRunnerLink.h"
#include "UI/FSDSStackStarter.h"
#include "UI/FSDSWidgets.h"
#include "UI/SFSDSBenchPage.h"

#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWrapBox.h"

#define LOCTEXT_NAMESPACE "FSDSJobsPage"

// Always qualified: the UI files share unity blobs.
namespace JobsUi
{
	constexpr double EveryS = 3.0;
	constexpr int32 LogLines = 200;
	constexpr int32 MaxSquares = 24;
	// column widths of the table, in shares
	constexpr float CJob = 3.f, CProgress = 2.f, CAnswer = 3.f, CWho = 1.6f, CWhen = 1.f;

	FLinearColor Level(const FString& L)
	{
		return L == TEXT("ok") ? FSDSTheme::Good : L == TEXT("warn") ? FSDSTheme::Warn : L == TEXT("bad") ? FSDSTheme::Bad : FSDSTheme::Muted;
	}

	TSharedRef<SWidget> Square(bool bFinished)
	{
		TSharedRef<SWidget> Fill = SNew(SBorder).BorderImage(FSDSUi::White())
			.BorderBackgroundColor(bFinished ? FSDSTheme::Good : FSDSTheme::Bad);
		if (bFinished) return SNew(SBox).WidthOverride(13.f).HeightOverride(13.f) [ Fill ];
		// not finished: an outline, so it reads without the colour
		return SNew(SBox).WidthOverride(13.f).HeightOverride(13.f)
			[
				SNew(SBorder).BorderImage(FSDSUi::White()).BorderBackgroundColor(FSDSTheme::Bad).Padding(2.f)
				[
					SNew(SBorder).BorderImage(FSDSUi::White()).BorderBackgroundColor(FSDSTheme::Card)
				]
			];
	}

	TSharedRef<SWidget> RowFrame(TSharedRef<SHorizontalBox> Row, const FLinearColor& Fill)
	{
		return SNew(SBorder).BorderImage(FSDSUi::White()).BorderBackgroundColor(Fill).Padding(FMargin(10.f, 6.f)) [ Row ];
	}

	void Cell(const TSharedRef<SHorizontalBox>& Row, float Share, TSharedRef<SWidget> Content)
	{
		Row->AddSlot().FillWidth(Share).VAlign(VAlign_Top).Padding(0, 0, 10, 0) [ Content ];
	}

	TSharedRef<SWidget> Head(std::initializer_list<TPair<FText, float>> Columns, float ActionsW)
	{
		TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox);
		for (const TPair<FText, float>& C : Columns) Cell(Row, C.Value, FSDSUi::Text(C.Key, 9, FSlateColor(FLinearColor::White), TEXT("Mono")));
		if (ActionsW > 0.f) Row->AddSlot().AutoWidth() [ SNew(SBox).WidthOverride(ActionsW) ];
		return RowFrame(Row, FSDSTheme::Green);
	}
}

void SFSDSJobsPage::Construct(const FArguments& InArgs)
{
	IsActive = InArgs._IsActive;
	Client = InArgs._Client;
	OnNewRun = InArgs._OnNewRun;
	OnLaunchAgain = InArgs._OnLaunchAgain;
	ChildSlot
	[
		SNew(SScrollBox)
		+ SScrollBox::Slot() [ SAssignNew(Body, SVerticalBox) ]
	];
	Rebuild();
	RegisterActiveTimer(0.25f, FWidgetActiveTimerDelegate::CreateSP(this, &SFSDSJobsPage::Poll));
}

EActiveTimerReturnType SFSDSJobsPage::Poll(double, float)
{
	// Hidden in the menu's switcher, this timer doesn't run at all, so it never saw
	// the page go: after a gap it is being shown again, and reads everything anew.
	const double Polled = FPlatformTime::Seconds();
	if (Polled - LastPolled > 1.0) bWasActive = false;
	LastPolled = Polled;
	const bool bActive = IsActive.Get(true);
	const double T = FPlatformTime::Seconds();
	if (bActive && !bWasActive) Next = 0.0;
	bWasActive = bActive;
	// the team's jobs move without the backend
	if (bActive && FFSDSRunnerLink::Get().Revision() != RunnerShown)
	{
		Merge();
		if (const FJob* Open = Find(OpenId); Open && Open->bTeam) FetchTeamDetail();
		Rebuild();
	}
	if (bActive && T >= Next)
	{
		FetchQueue();
		const FJob* J = Find(OpenId);
		// a running job's log and answer move; a finished one is asked once
		if (J && J->bTeam) FetchTeamDetail();
		else if (!OpenId.IsEmpty() && (!bDetailKnown || (J && J->IsLive()))) FetchDetail();
	}
	return EActiveTimerReturnType::Continue;
}

void SFSDSJobsPage::ShowList()
{
	OpenId.Reset();
	Note.Reset();
	Rebuild();
}

const SFSDSJobsPage::FJob* SFSDSJobsPage::Find(const FString& Id) const
{
	return Jobs.FindByPredicate([&Id](const FJob& J) { return J.Id == Id; });
}

FString SFSDSJobsPage::ResultsDir()
{
	const FString Repo = FFSDSStackStarter::FindComposeDir();
	return Repo.IsEmpty() ? FString() : FPaths::ConvertRelativePathToFull(FPaths::Combine(Repo, TEXT("tools/sim_benchmark/results")));
}

FString SFSDSJobsPage::JobDir(const FString& Id)
{
	const FString Results = ResultsDir();
	if (Results.IsEmpty() || Id.IsEmpty()) return FString();
	const FString Dir = FPaths::Combine(Results, TEXT(".bench/queue"), Id);
	return FPaths::DirectoryExists(Dir) ? Dir : FString();
}

FString SFSDSJobsPage::LogTail(const FString& Path)
{
	if (Path.IsEmpty()) return FString();
	const TUniquePtr<FArchive> File(IFileManager::Get().CreateFileReader(*Path, FILEREAD_AllowWrite | FILEREAD_Silent));
	if (!File) return FString();
	// the last part only: a long run's log is megabytes
	const int64 Size = File->TotalSize(), Take = FMath::Min<int64>(Size, 32 * 1024);
	TArray<uint8> Bytes;
	Bytes.SetNumZeroed(Take + 1);
	File->Seek(Size - Take);
	File->Serialize(Bytes.GetData(), Take);
	TArray<FString> Lines;
	FString(UTF8_TO_TCHAR(reinterpret_cast<const ANSICHAR*>(Bytes.GetData()))).ParseIntoArrayLines(Lines, false);
	while (Lines.Num() > JobsUi::LogLines) Lines.RemoveAt(0);
	return FString::Join(Lines, TEXT("\n"));
}

void SFSDSJobsPage::FetchQueue()
{
	Next = FPlatformTime::Seconds() + JobsUi::EveryS;
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSJobsPage> Weak = SharedThis(this);
	Client->Get(TEXT("/api/bench/queue"), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSJobsPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		const TSharedPtr<FJsonObject> O = R.Object();
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (!R.Ok() || !O.IsValid() || !O->TryGetArrayField(TEXT("jobs"), List))
		{
			if (!R.Reached() && Self->Note.IsEmpty())
			{
				Self->Note = FFSDSStackStarter::FindComposeDir().IsEmpty()
					? TEXT("Mission Control's backend isn't running, and the team's code isn't on this PC. ") + FFSDSStackStarter::NoCodeHint()
					: FString(TEXT("Mission Control's backend isn't up yet: the sim is starting it."));
				Self->bNoteError = true;
				Self->Rebuild();
			}
			return;   // keep what's shown; try again next poll
		}
		if (Self->Note.StartsWith(TEXT("Mission Control's backend isn't"))) Self->Note.Reset();
		Self->bKnown = true;
		const TSharedPtr<FJsonObject>* W = nullptr;
		Self->bWorkerAlive = Self->bWorkerStopping = false;
		if (O->TryGetObjectField(TEXT("worker"), W))
		{
			(*W)->TryGetBoolField(TEXT("alive"), Self->bWorkerAlive);
			(*W)->TryGetBoolField(TEXT("stopping"), Self->bWorkerStopping);
		}
		if (Self->bWorkerAlive) Self->WorkerStartingUntil = 0.0;
		const TSharedPtr<FJsonObject>* Bw = nullptr;
		Self->bSignedIn = false;
		if (O->TryGetObjectField(TEXT("benchweb"), Bw)) (*Bw)->TryGetBoolField(TEXT("signed_in"), Self->bSignedIn);
		TArray<FJob> Jobs;
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			const TSharedPtr<FJsonObject>* JO = nullptr;
			if (!V.IsValid() || !V->TryGetObject(JO)) continue;
			FJob J;
			(*JO)->TryGetStringField(TEXT("id"), J.Id);
			(*JO)->TryGetStringField(TEXT("name"), J.Name);
			if (J.Name.IsEmpty()) J.Name = J.Id;
			(*JO)->TryGetStringField(TEXT("state"), J.State);
			(*JO)->TryGetStringField(TEXT("created"), J.Created);
			(*JO)->TryGetStringField(TEXT("requested_by"), J.RequestedBy);
			(*JO)->TryGetBoolField(TEXT("cancel_requested"), J.bCancelRequested);
			(*JO)->TryGetStringField(TEXT("target"), J.Target);
			(*JO)->TryGetStringField(TEXT("runner"), J.Runner);
			(*JO)->TryGetStringField(TEXT("url"), J.Url);
			(*JO)->TryGetStringField(TEXT("answer"), J.Answer);
			(*JO)->TryGetStringField(TEXT("level"), J.Level);
			const TArray<TSharedPtr<FJsonValue>>* Sq = nullptr;
			if ((*JO)->TryGetArrayField(TEXT("squares"), Sq)) for (const auto& S : *Sq) J.Squares.Add(S->AsBool());
			const TSharedPtr<FJsonObject>* Kp = nullptr;
			if ((*JO)->TryGetObjectField(TEXT("keep"), Kp))
			{
				(*Kp)->TryGetBoolField(TEXT("uploading"), J.bKeepUploading);
				(*Kp)->TryGetStringField(TEXT("error"), J.KeepError);
				(*Kp)->TryGetBoolField(TEXT("retry"), J.bKeepRetries);
			}
			const TSharedPtr<FJsonObject>* Et = nullptr;
			if ((*JO)->TryGetObjectField(TEXT("eta"), Et))
			{
				FString Start, End;
				(*Et)->TryGetStringField(TEXT("start"), Start);
				(*Et)->TryGetStringField(TEXT("end"), End);
				bool bAtLeast = false;
				(*Et)->TryGetBoolField(TEXT("lower_bound"), bAtLeast);
				const FString About = bAtLeast ? TEXT("at least ") : TEXT("");
				if (J.State == TEXT("running")) J.Eta = End.IsEmpty() ? TEXT("no estimate yet") : TEXT("ends around ") + FSDSUi::When(End);
				else if (!Start.IsEmpty()) J.Eta = TEXT("starts ") + About + TEXT("around ") + FSDSUi::When(Start)
					+ (End.IsEmpty() ? FString() : TEXT(", ends around ") + FSDSUi::When(End));
			}
			const TSharedPtr<FJsonObject>* St = nullptr;
			if ((*JO)->TryGetObjectField(TEXT("status"), St))
			{
				(*St)->TryGetStringField(TEXT("current"), J.Current);
				const TSharedPtr<FJsonObject>* Pr = nullptr;
				if ((*St)->TryGetObjectField(TEXT("progress"), Pr))
				{
					double Fraction = 0.0;
					(*Pr)->TryGetStringField(TEXT("detail"), J.Progress);
					if (!J.Progress.IsEmpty() && (*Pr)->TryGetNumberField(TEXT("fraction"), Fraction))
					{
						J.Progress += FString::Printf(TEXT(" (%d%%)"), FMath::RoundToInt(100.0 * Fraction));
					}
				}
				(*St)->TryGetStringField(TEXT("waiting"), J.Waiting);
				(*St)->TryGetStringField(TEXT("error"), J.Error);
				(*St)->TryGetNumberField(TEXT("done"), J.Done);
				(*St)->TryGetNumberField(TEXT("total"), J.Total);
			}
			Jobs.Add(MoveTemp(J));
		}
		FString Key = FString::Printf(TEXT("%d%d%d|"), Self->bWorkerAlive, Self->bWorkerStopping, Self->bSignedIn);
		for (const FJob& J : Jobs)
		{
			Key += J.Progress + J.Eta;
			Key += FString::Printf(TEXT("%s|%s|%d/%d|%s|%s|%s|%d|%s|%d|%s|%s\n"), *J.Id, *J.State, J.Done, J.Total, *J.Current,
				*J.Waiting, *J.Error, J.bCancelRequested ? 1 : 0, *J.Url, J.bKeepUploading ? 1 : 0, *J.KeepError,
				*J.Answer);
		}
		Self->Backend = MoveTemp(Jobs);
		Self->Merge();
		// Rebuild only on a change: a rebuild under the cursor eats a click.
		if (Key != Self->Shown)
		{
			Self->Shown = Key;
			Self->Rebuild();
		}
	}, 15.f);
}

void SFSDSJobsPage::Merge()
{
	const FFSDSRunnerLink& Link = FFSDSRunnerLink::Get();
	RunnerShown = Link.Revision();
	Jobs = Backend;
	for (const FFSDSRunnerLink::FJob& T : Link.Jobs())
	{
		const FString Id = FString::Printf(TEXT("bw-%d"), T.Id);
		// signed in, my own job for this PC is in the backend's list too: one row
		FJob* J = Jobs.FindByPredicate([&Id](const FJob& X) { return X.Id == Id; });
		if (!J)
		{
			J = &Jobs.AddDefaulted_GetRef();
			J->Id = Id;
			J->Target = TEXT("runner");
			J->Created = T.Created;
			J->bOnlyTeam = true;
		}
		J->bTeam = true;
		J->Name = T.Label;
		J->State = T.State;
		J->Phase = T.Phase;
		J->RequestedBy = T.Who;
		J->Runner = TEXT("benchweb, this PC");
		J->Url = Link.Url().IsEmpty() ? FString() : FString::Printf(TEXT("%s/jobs/%d"), *Link.Url(), T.Id);
		J->Error = T.Error;
		J->Log = T.Log;
		J->Dir = T.Dir;
		J->Squares = T.Squares;
		int32 Finished = 0;
		for (bool b : T.Squares) Finished += b ? 1 : 0;
		if (!J->IsLive())
		{
			J->Answer = T.Squares.Num() == 0 ? FString() : FString::Printf(TEXT("%d of %d runs finished"), Finished, T.Squares.Num());
			J->Level = Finished == T.Squares.Num() ? TEXT("ok") : TEXT("bad");
		}
		J->Current = T.Phase == TEXT("running") ? TEXT("using this PC") : T.Phase == TEXT("preparing") ? TEXT("getting ready") : TEXT("");
		J->Progress.Reset();
		J->Waiting = T.Phase == TEXT("held") ? (Link.IsPaused() ? TEXT("team jobs are paused here") : TEXT("you're driving"))
			: T.State == TEXT("queued") ? TEXT("its turn") : TEXT("");
	}
	// both write ISO 8601 in UTC, so the text sorts by time
	Jobs.StableSort([](const FJob& A, const FJob& B) { return A.Created > B.Created; });
}

void SFSDSJobsPage::FetchTeamDetail()
{
	const FJob* J = Find(OpenId);
	if (!J) return;
	Runs.Reset();
	for (const FFSDSRunnerLink::FJob& T : FFSDSRunnerLink::Get().Jobs())
	{
		if (FString::Printf(TEXT("bw-%d"), T.Id) != OpenId) continue;
		for (const FFSDSRunnerLink::FRun& R : T.Runs) Runs.Add({ R.Scenario, R.Seed, R.Outcome, FString(), R.BestLap, R.Cones, R.bFinished });
	}
	DetailAnswer = J->Answer;
	DetailLevel = J->Level;
	bDetailKnown = true;
	const FString Log = LogTail(J->Log);
	if (LogScroll.IsValid())
	{
		if (Log != LogShown)
		{
			LogShown = Log;
			LogText->SetText(FText::FromString(LogShown));
		}
		if (bFollowLog) LogScroll->ScrollToEnd();
	}
}

void SFSDSJobsPage::Open(const FString& Id)
{
	const FJob* J = Find(Id);
	if (J && J->Target == TEXT("runner") && !J->bTeam)
	{
		if (!J->Url.IsEmpty()) FPlatformProcess::LaunchURL(*J->Url, nullptr, nullptr);
		return;
	}
	OpenId = Id;
	Note.Reset();
	bDetailKnown = false;
	DetailError.Reset();
	DetailCode.Reset();
	DetailAnswer.Reset();
	DetailLevel.Reset();
	DetailSpec.Reset();
	Runs.Reset();
	const bool bTeam = J && J->bTeam;
	LogShown = LogTail(bTeam ? J->Log : JobDir(Id).IsEmpty() ? FString() : FPaths::Combine(JobDir(Id), TEXT("worker.log")));
	LogScroll.Reset();
	bFollowLog = true;
	if (bTeam) FetchTeamDetail();
	Rebuild();
	if (!bTeam) FetchDetail();
}

void SFSDSJobsPage::FetchDetail()
{
	const FString Log = LogTail(JobDir(OpenId).IsEmpty() ? FString() : FPaths::Combine(JobDir(OpenId), TEXT("worker.log")));
	if (LogScroll.IsValid())
	{
		if (Log != LogShown)
		{
			LogShown = Log;
			LogText->SetText(FText::FromString(LogShown));
		}
		// every time: wrapped text gets its height a frame late
		if (bFollowLog) LogScroll->ScrollToEnd();
	}
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSJobsPage> Weak = SharedThis(this);
	Client->Get(FString::Printf(TEXT("/api/bench/job/%s"), *FFSDSMissionControlClient::EncodeSegment(OpenId)), [Weak, Id = OpenId](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSJobsPage> Self = Weak.Pin();
		if (!Self.IsValid() || Self->OpenId != Id) return;
		const TSharedPtr<FJsonObject> O = R.Object();
		const FString Before = Self->DetailAnswer + Self->DetailCode + Self->DetailError + FString::FromInt(Self->Runs.Num());
		const bool bWas = Self->bDetailKnown;
		if (!R.Ok() || !O.IsValid())
		{
			if (!R.Reached()) return;
			Self->DetailError = TEXT("This backend is older than the sim: Settings, Rebuild pipeline, to see the answer and runs here.");
			Self->bDetailKnown = true;
		}
		else
		{
			Self->bDetailKnown = true;
			O->TryGetStringField(TEXT("answer"), Self->DetailAnswer);
			O->TryGetStringField(TEXT("level"), Self->DetailLevel);
			O->TryGetStringField(TEXT("code"), Self->DetailCode);
			const TSharedPtr<FJsonObject>* Spec = nullptr;
			if (O->TryGetObjectField(TEXT("spec"), Spec)) Self->DetailSpec = *Spec;
			Self->Runs.Reset();
			const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
			if (O->TryGetArrayField(TEXT("runs"), List))
			{
				for (const TSharedPtr<FJsonValue>& V : *List)
				{
					const TSharedPtr<FJsonObject>* RO = nullptr;
					if (!V.IsValid() || !V->TryGetObject(RO)) continue;
					FRun Run;
					(*RO)->TryGetStringField(TEXT("scenario"), Run.Scenario);
					(*RO)->TryGetStringField(TEXT("seed"), Run.Seed);
					(*RO)->TryGetStringField(TEXT("outcome"), Run.Outcome);
					(*RO)->TryGetStringField(TEXT("folder"), Run.Folder);
					(*RO)->TryGetBoolField(TEXT("finished"), Run.bFinished);
					double N = 0.0;
					Run.BestLap = (*RO)->TryGetNumberField(TEXT("best_lap"), N) && N > 0.0 ? FString::Printf(TEXT("%.3f s"), N) : FString(TEXT("-"));
					Run.Cones = (*RO)->TryGetNumberField(TEXT("cones"), N) ? FString::FromInt((int32)N) : FString(TEXT("-"));
					Self->Runs.Add(MoveTemp(Run));
				}
			}
		}
		if (!bWas || Before != Self->DetailAnswer + Self->DetailCode + Self->DetailError + FString::FromInt(Self->Runs.Num())) Self->Rebuild();
	}, 60.f);
}

void SFSDSJobsPage::Post(const FString& Path, const FString& What, const FString& Done, float Timeout)
{
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSJobsPage> Weak = SharedThis(this);
	Client->Post(Path, MakeShared<FJsonObject>(), [Weak, What, Done](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSJobsPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		Self->bNoteError = !R.Ok();
		Self->Note = R.Ok() ? Done : FString::Printf(TEXT("%s: %s"), *What,
			R.Reached() ? *R.Error : TEXT("Mission Control's backend isn't running"));
		Self->Next = 0.0;
		Self->Rebuild();
	}, Timeout);
}

void SFSDSJobsPage::OpenResults(const FString& Id)
{
	if (!Client.IsValid()) return;
	Note = TEXT("Writing the results page...");
	bNoteError = false;
	Rebuild();
	TWeakPtr<SFSDSJobsPage> Weak = SharedThis(this);
	// The first time, the reports are made too: that can take a while.
	Client->Post(FString::Printf(TEXT("/api/bench/results/%s/page"), *FFSDSMissionControlClient::EncodeSegment(Id)),
		MakeShared<FJsonObject>(), [Weak, Id](const FFSDSMcReply& R)
		{
			TSharedPtr<SFSDSJobsPage> Self = Weak.Pin();
			if (!Self.IsValid()) return;
			const TSharedPtr<FJsonObject> O = R.Object();
			FString File;
			Self->bNoteError = true;
			if (!R.Ok() || !O.IsValid() || !O->TryGetStringField(TEXT("file"), File))
			{
				Self->Note = R.Reached() ? FString::Printf(TEXT("Couldn't open the results: %s"), *R.Error)
					: FString(TEXT("Mission Control's backend isn't running."));
			}
			else
			{
				// The backend writes it in the results folder, which this PC has at the same place in the repository.
				const FString Path = FPaths::Combine(Self->JobDir(Id), File);
				if (!FPaths::FileExists(Path))
				{
					Self->Note = FString::Printf(TEXT("The results page was written, but this sim can't find it: %s"), *Path);
				}
				else
				{
					FPlatformProcess::LaunchFileInDefaultExternalApplication(*Path);
					Self->bNoteError = false;
					Self->Note = FString::Printf(TEXT("Opened %s"), *Path);
					FString Why;
					if (O->TryGetStringField(TEXT("note"), Why) && !Why.IsEmpty()) Self->Note += TEXT("\n") + Why;
				}
			}
			Self->Rebuild();
		}, 320.f);
}

void SFSDSJobsPage::OpenFoxglove(const FString& Id, bool bDesktop)
{
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSJobsPage> Weak = SharedThis(this);
	Client->Post(TEXT("/api/bench/benchweb/foxglove/") + FFSDSMissionControlClient::EncodeSegment(Id),
		MakeShared<FJsonObject>(), [Weak, bDesktop](const FFSDSMcReply& R)
		{
			TSharedPtr<SFSDSJobsPage> Self = Weak.Pin();
			if (!Self.IsValid()) return;
			const TSharedPtr<FJsonObject> O = R.Object();
			FString Link;
			Self->bNoteError = !R.Ok() || !O.IsValid() || !O->TryGetStringField(bDesktop ? TEXT("desktop") : TEXT("web"), Link);
			if (Self->bNoteError)
			{
				Self->Note = R.Reached() ? FString::Printf(TEXT("Couldn't open Foxglove: %s"), *R.Error)
					: FString(TEXT("Mission Control's backend isn't running."));
			}
			else
			{
				// The link holds the job's ticket: opened, never shown or logged.
				FPlatformProcess::LaunchURL(*Link, nullptr, nullptr);
				Self->Note = TEXT("Foxglove opened. It connects once the job's pipeline is up.");
			}
			Self->Rebuild();
		}, 30.f);
}

TSharedRef<SWidget> SFSDSJobsPage::CancelButton(const FString& Id)
{
	// A running job stops mid-benchmark: a second click within 4 s.
	return FSDSUi::Button(TAttribute<FText>::CreateLambda([this, Id]()
		{
			return FPlatformTime::Seconds() < CancelArmedUntil && CancelArmedFor == Id
				? LOCTEXT("CancelSure", "Click again to cancel") : LOCTEXT("Cancel", "Cancel");
		}),
		FSDSUi::EKind::Bad, [this, Id]()
		{
			if (FPlatformTime::Seconds() >= CancelArmedUntil || CancelArmedFor != Id)
			{
				CancelArmedFor = Id;
				CancelArmedUntil = FPlatformTime::Seconds() + 4.0;
				return;
			}
			CancelArmedUntil = 0.0;
			Post(FString::Printf(TEXT("/api/bench/cancel/%s"), *FFSDSMissionControlClient::EncodeSegment(Id)),
				TEXT("Couldn't cancel"), TEXT("Cancel asked."));
		}, true, 9);
}

TSharedRef<SWidget> SFSDSJobsPage::JobActions(const FJob& J)
{
	TSharedRef<SWrapBox> Out = SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(4.f, 4.f));
	const FString Id = J.Id, Enc = FFSDSMissionControlClient::EncodeSegment(J.Id);
	if (J.bOnlyTeam) return Out;
	if (J.State == TEXT("running") && J.Target == TEXT("runner"))
	{
		// The benchweb's link: Foxglove connected to the job, read-only.
		Out->AddSlot()
		[
			FSDSUi::Button(LOCTEXT("Fox", "Foxglove"), FSDSUi::EKind::Plain, [this, Id]() { OpenFoxglove(Id, false); }, true, 9)
		];
		Out->AddSlot()
		[
			FSDSUi::Button(LOCTEXT("FoxApp", "Foxglove app"), FSDSUi::EKind::Plain, [this, Id]() { OpenFoxglove(Id, true); }, true, 9)
		];
	}
	if (J.IsLive() && !J.bCancelRequested) Out->AddSlot() [ CancelButton(Id) ];
	return Out;
}

TSharedRef<SWidget> SFSDSJobsPage::ListRow(const FJob& J, bool bLive, bool bEven)
{
	TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox);
	JobsUi::Cell(Row, JobsUi::CJob, FSDSUi::LinkButton(
		FText::FromString(J.Target == TEXT("runner") && !J.bTeam ? J.Name + TEXT("  (benchweb)") : J.Name), [this, Id = J.Id]() { Open(Id); }));

	TSharedRef<SVerticalBox> Progress = SNew(SVerticalBox);
	TSharedRef<SVerticalBox> Answer = SNew(SVerticalBox);
	if (bLive)
	{
		const bool bRunning = J.State == TEXT("running");
		Progress->AddSlot().AutoHeight()
		[
			FSDSUi::Text(FText::FromString(J.bCancelRequested ? TEXT("cancelling") : TEXT("") + J.State), 10,
				FSlateColor(bRunning ? FSDSTheme::Good : FSDSTheme::Warn), TEXT("Bold"))
		];
		TArray<FString> Lines;
		if (J.Total > 0) Lines.Add(FString::Printf(TEXT("%d of %d done"), J.Done, J.Total));
		if (bRunning && !J.Current.IsEmpty()) Lines.Add(J.Progress.IsEmpty() ? J.Current : J.Progress);
		if (!bRunning && !J.Waiting.IsEmpty()) Lines.Add(TEXT("waiting: ") + J.Waiting);
		if (!J.Eta.IsEmpty()) Lines.Add(J.Eta);
		for (const FString& L : Lines) Progress->AddSlot().AutoHeight() [ FSDSUi::Muted(FText::FromString(L), 9) ];
		JobsUi::Cell(Row, JobsUi::CProgress + JobsUi::CAnswer, Progress);
	}
	else
	{
		TSharedRef<SWrapBox> Squares = SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(3.f, 3.f));
		for (int32 i = 0; i < FMath::Min(J.Squares.Num(), JobsUi::MaxSquares); ++i) Squares->AddSlot() [ JobsUi::Square(J.Squares[i]) ];
		JobsUi::Cell(Row, JobsUi::CProgress, Squares);
		const FString Said = !J.Answer.IsEmpty() ? J.Answer : J.Target == TEXT("runner") ? J.State + TEXT(": open in the benchweb") : J.State;
		Answer->AddSlot().AutoHeight()
		[
			FSDSUi::Text(FText::FromString(Said), 10, FSlateColor(J.Answer.IsEmpty() ? FSDSTheme::Muted : JobsUi::Level(J.Level)), TEXT("Bold"))
		];
		if (!J.Error.IsEmpty() && J.Answer.IsEmpty())
		{
			// a row says the first line; a crash's traceback is on the job's page
			FString First = J.Error;
			int32 Nl = INDEX_NONE;
			if (First.FindChar(TEXT('\n'), Nl)) First.LeftInline(Nl);
			Answer->AddSlot().AutoHeight() [ FSDSUi::Text(FText::FromString(First), 9, FSlateColor(FSDSTheme::Bad)) ];
		}
		if (!J.KeepError.IsEmpty())
		{
			Answer->AddSlot().AutoHeight()
			[
				FSDSUi::Text(FText::FromString(J.bKeepRetries ? TEXT("Not uploaded yet: ") + J.KeepError : TEXT("The upload failed: ") + J.KeepError),
					9, FSlateColor(FSDSTheme::Bad))
			];
		}
		JobsUi::Cell(Row, JobsUi::CAnswer, Answer);
	}

	TSharedRef<SVerticalBox> Who = SNew(SVerticalBox);
	Who->AddSlot().AutoHeight() [ FSDSUi::Text(FText::FromString(J.RequestedBy), 10) ];
	Who->AddSlot().AutoHeight()
	[
		FSDSUi::Muted(FText::FromString(J.Target == TEXT("runner") ? J.Runner : J.Url.IsEmpty() ? FString(TEXT("This PC")) : FString(TEXT("This PC, uploaded"))), 9)
	];
	JobsUi::Cell(Row, JobsUi::CWho, Who);
	JobsUi::Cell(Row, JobsUi::CWhen, FSDSUi::Text(FText::FromString(FSDSUi::When(J.Created)), 10));
	if (bLive) Row->AddSlot().AutoWidth() [ SNew(SBox).WidthOverride(230.f) [ JobActions(J) ] ];
	return JobsUi::RowFrame(Row, bEven ? FSDSTheme::Soft : FSDSTheme::Card);
}

void SFSDSJobsPage::Rebuild()
{
	if (!Body.IsValid()) return;
	Body->ClearChildren();
	if (OpenId.IsEmpty()) RebuildList();
	else RebuildDetail();
}

void SFSDSJobsPage::RebuildList()
{
	TSharedRef<SHorizontalBox> Bar = SNew(SHorizontalBox);
	const FText Names[] = { LOCTEXT("All", "All"), LOCTEXT("Live", "Waiting and running"), LOCTEXT("Finished", "Finished") };
	for (int32 i = 0; i < 3; ++i)
	{
		Bar->AddSlot().AutoWidth().Padding(0, 0, 6, 0)
		[
			FSDSUi::Choice(Names[i], [this, i]() { return Filter == i; }, [this, i]() { Filter = i; Rebuild(); })
		];
	}
	Bar->AddSlot().FillWidth(1.f);
	const bool bStarting = FPlatformTime::Seconds() < WorkerStartingUntil;
	Bar->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 10, 0)
	[
		SNew(STextBlock).Font(FSDSTheme::Font(10))
		.ColorAndOpacity(bWorkerAlive ? FSDSTheme::Good : FSDSTheme::Muted)
		.Text(!bKnown ? LOCTEXT("Asking", "Asking the backend...")
			: bWorkerAlive && bWorkerStopping ? LOCTEXT("Stopping", "Worker stopping once no job is running")
			: bWorkerAlive ? LOCTEXT("Running", "Worker running: one job at a time")
			: bStarting ? LOCTEXT("Starting", "Starting the worker...")
			: LOCTEXT("NoWorker", "No worker: local jobs wait until you start it"))
	];
	Bar->AddSlot().AutoWidth().Padding(0, 0, 6, 0)
	[
		FSDSUi::Button(bWorkerAlive ? LOCTEXT("Stop", "Stop worker") : LOCTEXT("Start", "Start worker"), FSDSUi::EKind::Plain, [this]()
		{
			if (bWorkerAlive)
			{
				Post(TEXT("/api/bench/worker/stop"), TEXT("Couldn't stop the worker"), TEXT("The worker stops once no job is running."));
				return;
			}
			FString Error;
			bNoteError = !SFSDSBenchPage::LaunchWorker(Error);
			Note = bNoteError ? Error : FString(TEXT("Starting the worker..."));
			if (!bNoteError) WorkerStartingUntil = FPlatformTime::Seconds() + 20.0;
			Next = 0.0;
			Rebuild();
		}, bKnown && !bWorkerStopping && !bStarting)
	];
	Bar->AddSlot().AutoWidth() [ FSDSUi::Button(LOCTEXT("NewRun", "New run"), FSDSUi::EKind::Go, [this]() { OnNewRun.ExecuteIfBound(); }) ];

	Body->AddSlot().AutoHeight().Padding(0, 0, 0, 8) [ FSDSUi::Title(LOCTEXT("Title", "Jobs")) ];
	Body->AddSlot().AutoHeight() [ Bar ];
	const FFSDSRunnerLink& Link = FFSDSRunnerLink::Get();
	if (Link.IsSetUp())
	{
		TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox);
		Row->AddSlot().FillWidth(1.f).VAlign(VAlign_Center)
		[
			FSDSUi::Text(FText::FromString(Link.IsAlive()
				? FString::Printf(TEXT("This PC is the benchweb runner %s: the team's jobs for it are listed here too. They wait while you drive."), *Link.Runner())
				: FString(TEXT("The runner agent isn't running: no team jobs come to this PC now."))),
				10, FSlateColor(Link.IsAlive() ? FSDSTheme::Ink : FSDSTheme::Muted))
		];
		Row->AddSlot().AutoWidth().VAlign(VAlign_Center)
		[
			FSDSUi::Choice(LOCTEXT("Pause", "Pause team jobs"), []() { return FFSDSRunnerLink::Get().IsPaused(); },
				[this]() { FFSDSRunnerLink::Get().SetPaused(!FFSDSRunnerLink::Get().IsPaused()); Merge(); Rebuild(); },
				LOCTEXT("PauseTip", "Team jobs that haven't started wait until you turn this off or close the sim. A running one goes on."))
		];
		Body->AddSlot().AutoHeight().Padding(0, 8, 0, 0) [ Row ];
	}
	if (!Note.IsEmpty())
	{
		Body->AddSlot().AutoHeight().Padding(0, 8, 0, 0) [ FSDSUi::Text(FText::FromString(Note), 10, FSlateColor(bNoteError ? FSDSTheme::Bad : FSDSTheme::Gold)) ];
	}

	auto Section = [this](const FText& Heading, bool bLive)
	{
		Body->AddSlot().AutoHeight().Padding(0, 16, 0, 6) [ FSDSUi::Text(Heading, 13, FSlateColor(FLinearColor::White), TEXT("Title")) ];
		int32 N = 0;
		for (const FJob& J : Jobs)
		{
			if (J.IsLive() != bLive) continue;
			if (N == 0)
			{
				Body->AddSlot().AutoHeight()
				[
					bLive ? JobsUi::Head({ { LOCTEXT("HJob", "JOB"), JobsUi::CJob }, { LOCTEXT("HProgress", "PROGRESS"), JobsUi::CProgress + JobsUi::CAnswer },
							{ LOCTEXT("HWho", "WHO"), JobsUi::CWho }, { LOCTEXT("HWhen", "WHEN"), JobsUi::CWhen } }, 230.f)
						: JobsUi::Head({ { LOCTEXT("HJob2", "JOB"), JobsUi::CJob }, { LOCTEXT("HRuns", "RUNS"), JobsUi::CProgress },
							{ LOCTEXT("HAnswer", "ANSWER"), JobsUi::CAnswer }, { LOCTEXT("HWho2", "WHO"), JobsUi::CWho }, { LOCTEXT("HWhen2", "WHEN"), JobsUi::CWhen } }, 0.f)
				];
			}
			Body->AddSlot().AutoHeight() [ ListRow(J, bLive, N % 2 == 1) ];
			++N;
		}
		if (N == 0)
		{
			Body->AddSlot().AutoHeight()
			[
				FSDSUi::Muted(bLive ? LOCTEXT("NoneLive", "Nothing waiting or running.") : LOCTEXT("NoneDone", "Nothing finished yet."))
			];
		}
	};
	if (Filter != 2) Section(LOCTEXT("SecLive", "Running and waiting"), true);
	if (Filter != 1) Section(LOCTEXT("SecDone", "Finished"), false);
}

void SFSDSJobsPage::RebuildDetail()
{
	const FJob* J = Find(OpenId);
	Body->AddSlot().AutoHeight().HAlign(HAlign_Left) [ FSDSUi::LinkButton(LOCTEXT("Back", "< Jobs"), [this]() { ShowList(); }, 10, false) ];
	Body->AddSlot().AutoHeight() [ FSDSUi::Title(FText::FromString(J ? J->Name : OpenId)) ];
	TArray<FString> Sub;
	if (J) Sub = { J->bTeam ? TEXT("benchweb job for this PC") : TEXT("This PC"), J->RequestedBy, FSDSUi::When(J->Created), J->State };
	if (!DetailCode.IsEmpty()) Sub.Add(DetailCode);
	Body->AddSlot().AutoHeight() [ FSDSUi::Muted(FText::FromString(FString::Join(Sub, TEXT("  ·  ")))) ];

	// the answer: its first part big, the rest under it
	FString Big = DetailAnswer, Rest;
	DetailAnswer.Split(TEXT(" · "), &Big, &Rest);
	const bool bLive = J && J->IsLive();
	if (bLive)
	{
		Big = J->State == TEXT("running") ? TEXT("Running") : TEXT("Waiting");
		Rest = J->State == TEXT("running") ? J->Current : J->Waiting.IsEmpty() ? FString() : TEXT("for ") + J->Waiting;
		if (J->State == TEXT("queued") && J->Phase == TEXT("held")) Rest = TEXT("Waiting while ") + J->Waiting + TEXT(".");
	}
	else if (Big.IsEmpty()) Big = J ? J->State : TEXT("...");
	const FLinearColor Colour = bLive ? FSDSTheme::Warn : JobsUi::Level(DetailLevel);
	TSharedRef<SVerticalBox> Answer = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight() [ FSDSUi::Text(FText::FromString(Big), 18, FSlateColor(Colour), TEXT("Title")) ];
	if (!Rest.IsEmpty()) Answer->AddSlot().AutoHeight() [ FSDSUi::Text(FText::FromString(Rest), 11) ];
	if (J && !J->Error.IsEmpty()) Answer->AddSlot().AutoHeight() [ FSDSUi::Text(FText::FromString(J->Error), 10, FSlateColor(FSDSTheme::Bad)) ];
	Answer->AddSlot().AutoHeight().Padding(0, 4, 0, 0)
	[
		FSDSUi::Muted(J && J->bTeam ? LOCTEXT("TeamCompared", "Better or worse against another job: Open in benchweb.")
			: LOCTEXT("NotCompared", "Not compared: better or worse needs another job, which the benchweb does."), 9)
	];
	Body->AddSlot().AutoHeight().Padding(0, 10)
	[
		SNew(SBorder).BorderImage(FSDSUi::White()).BorderBackgroundColor(Colour).Padding(FMargin(6.f, 0.f, 0.f, 0.f))
		[
			SNew(SBorder).BorderImage(FSDSUi::White()).BorderBackgroundColor(FSDSTheme::Card).Padding(FMargin(16.f, 10.f)) [ Answer ]
		]
	];

	const bool bTeam = J && J->bTeam;
	const FString Id = OpenId, Dir = bTeam ? J->Dir : JobDir(OpenId);
	const FString LogFile = bTeam ? J->Log : Dir.IsEmpty() ? FString() : FPaths::Combine(Dir, TEXT("worker.log"));
	TSharedRef<SHorizontalBox> Buttons = SNew(SHorizontalBox);
	auto Add = [&Buttons](TSharedRef<SWidget> W) { Buttons->AddSlot().AutoWidth().Padding(0, 0, 6, 0) [ W ]; };
	if (J && !bLive && !bTeam) Add(FSDSUi::Button(LOCTEXT("Results", "Open full results"), FSDSUi::EKind::Go, [this, Id]() { OpenResults(Id); }));
	if (J && !bLive && !bTeam && bSignedIn && J->Url.IsEmpty() && J->State != TEXT("cancelled"))
	{
		Add(FSDSUi::Button(J->bKeepUploading ? LOCTEXT("Keeping", "Uploading...") : LOCTEXT("Keep", "Upload to benchweb"), FSDSUi::EKind::Plain, [this, Id]()
		{
			Post(TEXT("/api/bench/benchweb/keep/") + FFSDSMissionControlClient::EncodeSegment(Id), TEXT("Couldn't upload it"),
				TEXT("It is in the benchweb."), 900.f);   // the reports, the bundle and the upload
			Note = TEXT("Uploading to the benchweb...");
			Rebuild();
		}, !J->bKeepUploading));
	}
	if (J && !J->Url.IsEmpty()) Add(FSDSUi::Button(LOCTEXT("OpenBw", "Open in benchweb"), FSDSUi::EKind::Plain, [Url = J->Url]() { FPlatformProcess::LaunchURL(*Url, nullptr, nullptr); }));
	if (DetailSpec.IsValid()) Add(FSDSUi::Button(LOCTEXT("Again", "Launch again"), FSDSUi::EKind::Plain, [this]() { OnLaunchAgain.ExecuteIfBound(DetailSpec); }));
	if (!Dir.IsEmpty()) Add(FSDSUi::Button(LOCTEXT("Folder", "Open folder"), FSDSUi::EKind::Plain, [Dir]() { FPlatformProcess::ExploreFolder(*Dir); }));
	if (J && bLive && !bTeam && !J->bCancelRequested) Add(CancelButton(Id));
	Body->AddSlot().AutoHeight() [ Buttons ];
	if (!Note.IsEmpty())
	{
		Body->AddSlot().AutoHeight().Padding(0, 6, 0, 0) [ FSDSUi::Text(FText::FromString(Note), 10, FSlateColor(bNoteError ? FSDSTheme::Bad : FSDSTheme::Gold)) ];
	}

	TSharedRef<SVerticalBox> Left = SNew(SVerticalBox);
	Left->AddSlot().AutoHeight().Padding(0, 0, 0, 6) [ FSDSUi::Text(LOCTEXT("Runs", "Runs"), 13, FSlateColor(FLinearColor::White), TEXT("Title")) ];
	if (!DetailError.IsEmpty()) Left->AddSlot().AutoHeight() [ FSDSUi::Text(FText::FromString(DetailError), 10, FSlateColor(FSDSTheme::Warn)) ];
	if (Runs.Num() == 0)
	{
		Left->AddSlot().AutoHeight()
		[
			FSDSUi::Muted(bLive ? LOCTEXT("RunsLater", "Its runs show here when it finishes.")
				: LOCTEXT("NoRuns", "No mission runs here. A bag benchmark's numbers are in the full results."))
		];
	}
	else
	{
		Left->AddSlot().AutoHeight()
		[
			JobsUi::Head({ { LOCTEXT("RSeed", "RUN"), 3.f }, { LOCTEXT("ROutcome", "FINISHED"), 1.6f }, { LOCTEXT("RLap", "BEST LAP"), 1.2f },
				{ LOCTEXT("RCones", "CONES DOWN"), 1.2f } }, 90.f)
		];
		int32 N = 0;
		for (const FRun& R : Runs)
		{
			TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox);
			JobsUi::Cell(Row, 3.f, FSDSUi::Text(FText::FromString(R.Scenario + TEXT("  seed ") + R.Seed)));
			JobsUi::Cell(Row, 1.6f, FSDSUi::Text(FText::FromString(R.Outcome), 10, FSlateColor(R.bFinished ? FSDSTheme::Good : FSDSTheme::Bad)));
			JobsUi::Cell(Row, 1.2f, FSDSUi::Text(FText::FromString(R.BestLap)));
			JobsUi::Cell(Row, 1.2f, FSDSUi::Text(FText::FromString(R.Cones)));
			const FString Folder = FPaths::Combine(ResultsDir(), R.Folder);
			Row->AddSlot().AutoWidth()
			[
				SNew(SBox).WidthOverride(90.f)
				[
					R.Folder.IsEmpty() ? SNullWidget::NullWidget
					: TSharedRef<SWidget>(FSDSUi::LinkButton(LOCTEXT("Recording", "recording"), [Folder]() { FPlatformProcess::ExploreFolder(*Folder); }))
				]
			];
			Left->AddSlot().AutoHeight() [ JobsUi::RowFrame(Row, N++ % 2 ? FSDSTheme::Soft : FSDSTheme::Card) ];
		}
	}

	if (!LogScroll.IsValid())
	{
		LogScroll = SNew(SScrollBox)
			.OnUserScrolled_Lambda([this](float Offset)
			{
				// back at the end follows again
				bFollowLog = LogScroll.IsValid() && Offset >= LogScroll->GetScrollOffsetOfEnd() - 4.f;
			})
			+ SScrollBox::Slot()
			[
				SAssignNew(LogText, STextBlock).Font(FSDSTheme::Font(9, TEXT("Mono"))).ColorAndOpacity(FSDSTheme::Ink).AutoWrapText(true)
				.Text(!LogShown.IsEmpty() ? FText::FromString(LogShown)
					: bTeam ? LOCTEXT("NoTeamLog", "No log on this PC: it is written when the job starts here.")
					: LOCTEXT("NoLog", "No log on this PC yet: the worker writes it when it takes the job."))
			];
		LogScroll->ScrollToEnd();
		// and again once the text is laid out
		RegisterActiveTimer(0.2f, FWidgetActiveTimerDelegate::CreateLambda([this](double, float)
		{
			if (LogScroll.IsValid() && bFollowLog) LogScroll->ScrollToEnd();
			return EActiveTimerReturnType::Stop;
		}));
	}
	TSharedRef<SVerticalBox> Right = SNew(SVerticalBox);
	Right->AddSlot().AutoHeight().Padding(0, 0, 0, 6) [ FSDSUi::Text(LOCTEXT("Log", "Log"), 13, FSlateColor(FLinearColor::White), TEXT("Title")) ];
	Right->AddSlot().AutoHeight()
	[
		SNew(SBox).HeightOverride(360.f)
		[
			FSDSUi::Box(LogScroll.ToSharedRef())
		]
	];
	if (!LogFile.IsEmpty())
	{
		Right->AddSlot().AutoHeight().HAlign(HAlign_Left)
		[
			FSDSUi::LinkButton(LOCTEXT("OpenLog", "Open the log file"), [LogFile]()
			{
				FPlatformProcess::LaunchFileInDefaultExternalApplication(*LogFile);
			})
		];
	}
	Body->AddSlot().AutoHeight().Padding(0, 16, 0, 0)
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0, 0, 20, 0) [ Left ]
		+ SHorizontalBox::Slot().FillWidth(1.f) [ Right ]
	];
}

#undef LOCTEXT_NAMESPACE
