#include "UI/SFSDSBenchPage.h"
#include "UI/FSDSTheme.h"

#include "UI/FSDSMissionControlClient.h"
#include "UI/FSDSStackStarter.h"

#include "GenericPlatform/GenericPlatformHttp.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformApplicationMisc.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Input/SSuggestionTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "FSDSBenchPage"

// Always qualified: the UI files share unity blobs.
namespace BenchUi
{
	const FLinearColor Accent = FSDSTheme::Gold;
	const FLinearColor Ink = FSDSTheme::Ink;
	const FLinearColor Muted = FSDSTheme::Muted;
	const FLinearColor Good = FSDSTheme::Good;
	const FLinearColor Bad = FSDSTheme::Bad;
	const FLinearColor Yellow = FSDSTheme::Warn;
	const FLinearColor Grey = FSDSTheme::Edge;
	const FLinearColor PlainBtn = FSDSTheme::PlainBtn;
	const FLinearColor GoBtn = FSDSTheme::GoBtn;
	const FLinearColor Card = FSDSTheme::Card;
	// Solid colours: the page is opaque, so the world behind doesn't show through.
	const FLinearColor Page = FSDSTheme::Ground;
	const FLinearColor Field = FSDSTheme::Soft;
	const FLinearColor Edge = FSDSTheme::Line;
	const FLinearColor ChoiceOff = FSDSTheme::Line;
	const FLinearColor ChoiceOffHover = FSDSTheme::ChoiceOffHover;
	const FLinearColor ChoiceOnText = FSDSTheme::GreenDeep;

	constexpr double QueueEveryS = 3.0;
	constexpr double RigEveryS = 15.0;     // the worker checks the rig once a minute
	constexpr double CheckAfterS = 0.5;    // after the last edit
	constexpr double WorkerStartS = 20.0;  // for its first heartbeat
	constexpr float LabelW = 170.f;
	constexpr float SideW = 400.f;

	const TCHAR* const Missions = TEXT("missions");
	const TCHAR* const PipelineOnSetting = TEXT("pipeline_on");
	const TCHAR* const OnThisPc = TEXT("bench_pc");
	const TCHAR* const OnPanda = TEXT("latte_panda");

	FSlateFontInfo Font(int32 Size, const TCHAR* Weight = TEXT("Regular"))
	{
		return FSDSTheme::Font(Size, Weight);
	}

	const FSlateBrush* White()
	{
		return FCoreStyle::Get().GetBrush("WhiteBrush");
	}

	TSharedRef<SWidget> Button(TAttribute<FText> Label, FLinearColor Color, TFunction<void()> OnClick, TAttribute<bool> Enabled = true)
	{
		return SNew(SButton)
			.IsFocusable(false)
			.ButtonColorAndOpacity(Color)
			.ContentPadding(FMargin(10.f, 4.f))
			.HAlign(HAlign_Center)
			.IsEnabled(Enabled)
			.OnClicked_Lambda([OnClick]() { OnClick(); return FReply::Handled(); })
			[
				SNew(STextBlock).Text(Label).Font(Font(10, TEXT("Bold"))).ColorAndOpacity(FLinearColor::White)
			];
	}

	/** A choice button in flat colours: on is filled amber with dark text, off is grey
	 *  with white text, a little lighter under the mouse. */
	TSharedRef<SWidget> Choice(TAttribute<FText> Label, TFunction<bool()> IsOn, TFunction<void()> OnPick,
		const FText& Tip = FText::GetEmpty(), TAttribute<bool> Enabled = true, int32 Size = 10)
	{
		// The fill needs the button's hover, and the button is made after its content.
		const TSharedRef<TWeakPtr<SButton>> Self = MakeShared<TWeakPtr<SButton>>();
		const TSharedRef<SButton> Btn = SNew(SButton)
			.IsFocusable(false)
			.ButtonStyle(&FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("NoBorder"))
			.ContentPadding(FMargin(0.f))
			.ToolTipText(Tip)
			.IsEnabled(Enabled)
			.OnClicked_Lambda([OnPick]() { OnPick(); return FReply::Handled(); })
			[
				SNew(SBorder)
				.BorderImage(White())
				.Padding(FMargin(10.f, 5.f))
				.BorderBackgroundColor_Lambda([IsOn, Self, Enabled]()
				{
					const TSharedPtr<SButton> B = Self->Pin();
					const bool bOn = Enabled.Get(true);
					FLinearColor C = IsOn() ? Accent : (B.IsValid() && B->IsHovered() && bOn) ? ChoiceOffHover : ChoiceOff;
					if (!bOn) C.A = 0.45f;
					return FSlateColor(C);
				})
				[
					SNew(STextBlock).Text(Label).Font(Font(Size, TEXT("Bold")))
					.ColorAndOpacity_Lambda([IsOn, Enabled]()
					{
						return FSlateColor(IsOn() ? ChoiceOnText : Enabled.Get(true) ? FLinearColor::White : Muted);
					})
				]
			];
		*Self = Btn;
		return Btn;
	}

	TSharedRef<SWidget> Heading(const FText& Title)
	{
		return SNew(STextBlock).Text(Title).Font(Font(10, TEXT("Bold"))).ColorAndOpacity(Accent);
	}

	TSharedRef<SWidget> Small(const TAttribute<FText>& Text, FLinearColor Color = Muted)
	{
		return SNew(STextBlock).Text(Text).Font(Font(10)).ColorAndOpacity(Color).AutoWrapText(true);
	}

	TSharedRef<SWrapBox> Wrap()
	{
		return SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(4.f, 4.f));
	}

	/** A form row: the label, then the control with its help under it. */
	TSharedRef<SWidget> Row(const FString& Label, const FString& Help, TSharedRef<SWidget> Control)
	{
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top).Padding(0, 5, 8, 0)
			[
				SNew(SBox).WidthOverride(LabelW)
				[
					SNew(STextBlock).Text(FText::FromString(Label)).Font(Font(10, TEXT("Bold"))).ColorAndOpacity(Ink).AutoWrapText(true)
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight() [ Control ]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 0)
				[
					SNew(STextBlock).Text(FText::FromString(Help)).Font(Font(10)).ColorAndOpacity(Muted).AutoWrapText(true)
					.Visibility(Help.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible)
				]
			];
	}

	FString Human(const FString& Name)
	{
		FString S = Name.Replace(TEXT("_"), TEXT(" "));
		if (S.Len() > 0) S[0] = FChar::ToUpper(S[0]);
		return S;
	}

	/** A run spec field this page sets, and the words it shows for it. */
	struct FSpecField
	{
		FString Path, Tab, Label, Help, Needs;
		TArray<FString> Targets;
		TArray<TPair<FString, FString>> Options;   // value, label

		FString Option(const FString& Value) const
		{
			for (const TPair<FString, FString>& O : Options) if (O.Key == Value) return O.Value;
			return Value;
		}
	};

	struct FRegistry
	{
		TArray<FSpecField> Fields;
		TArray<TArray<FString>> Segments;   // each field's path, split on '.'
		TMap<FString, TPair<FString, FString>> Benchmarks;   // name: title, about
	};

	// The fields this page sets: SFSDSBenchPageFields.inl, a JSON document that
	// tools/sim_benchmark/tests/test_schema.py checks against run_spec.py --print-schema
	// (the benchweb's form), both ways. A field drawn here must be registered there (SpecField).
	const char* const FieldsJson =
#include "UI/SFSDSBenchPageFields.inl"
		;

	const FRegistry& Registry()
	{
		static const FRegistry R = []()
		{
			FRegistry Out;
			TSharedPtr<FJsonObject> Doc;
			if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(FString(UTF8_TO_TCHAR(FieldsJson))), Doc) || !Doc.IsValid())
			{
				UE_LOG(LogTemp, Error, TEXT("FSDS Benchmarks: SFSDSBenchPageFields.inl isn't valid JSON; the page shows setting names"));
				return Out;
			}
			const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
			if (Doc->TryGetArrayField(TEXT("fields"), List))
			{
				for (const TSharedPtr<FJsonValue>& V : *List)
				{
					const TSharedPtr<FJsonObject>* O = nullptr;
					if (!V.IsValid() || !V->TryGetObject(O)) continue;
					FSpecField F;
					(*O)->TryGetStringField(TEXT("path"), F.Path);
					(*O)->TryGetStringField(TEXT("tab"), F.Tab);
					(*O)->TryGetStringField(TEXT("label"), F.Label);
					(*O)->TryGetStringField(TEXT("help"), F.Help);
					(*O)->TryGetStringField(TEXT("needs"), F.Needs);
					(*O)->TryGetStringArrayField(TEXT("targets"), F.Targets);
					const TSharedPtr<FJsonObject>* Opts = nullptr;
					if ((*O)->TryGetObjectField(TEXT("options"), Opts))
					{
						for (const auto& KV : (*Opts)->Values) F.Options.Emplace(FString(*KV.Key), KV.Value.IsValid() ? KV.Value->AsString() : FString());
					}
					TArray<FString> Seg;
					F.Path.ParseIntoArray(Seg, TEXT("."));
					Out.Segments.Add(MoveTemp(Seg));
					Out.Fields.Add(MoveTemp(F));
				}
			}
			const TSharedPtr<FJsonObject>* Benches = nullptr;
			if (Doc->TryGetObjectField(TEXT("benchmarks"), Benches))
			{
				for (const auto& KV : (*Benches)->Values)
				{
					const TArray<TSharedPtr<FJsonValue>>* Pair = nullptr;
					if (KV.Value.IsValid() && KV.Value->TryGetArray(Pair) && Pair->Num() == 2)
					{
						Out.Benchmarks.Add(FString(*KV.Key), TPair<FString, FString>((*Pair)[0]->AsString(), (*Pair)[1]->AsString()));
					}
				}
			}
			return Out;
		}();
		return R;
	}

	/** The registered field for a spec path ("benchmarks.missions.settings.laps"): the most
	 *  specific entry ("*" matches any key, "x_*" a prefix). Unregistered: empty, and a warning. */
	const FSpecField& SpecField(const FString& Path)
	{
		static const FSpecField None;
		static TSet<FString> Warned;
		TArray<FString> P;
		Path.ParseIntoArray(P, TEXT("."));
		const FRegistry& R = Registry();
		const FSpecField* Best = nullptr;
		int32 BestScore = -1;
		for (int32 I = 0; I < R.Fields.Num(); ++I)
		{
			const TArray<FString>& Q = R.Segments[I];
			if (Q.Num() != P.Num()) continue;
			int32 Score = 0;
			bool bOk = true;
			for (int32 J = 0; J < Q.Num() && bOk; ++J)
			{
				const bool bAny = Q[J] == TEXT("*"), bPrefix = !bAny && Q[J].EndsWith(TEXT("*"));
				bOk = bAny || (bPrefix ? P[J].StartsWith(Q[J].LeftChop(1)) : Q[J] == P[J]);
				Score += bAny ? 0 : bPrefix ? 1 : 2;
			}
			if (bOk && Score > BestScore) { Best = &R.Fields[I]; BestScore = Score; }
		}
		if (Best) return *Best;
		if (!Warned.Contains(Path))
		{
			Warned.Add(Path);
			UE_LOG(LogTemp, Warning, TEXT("FSDS Benchmarks: the page sets %s, which SFSDSBenchPageFields.inl doesn't register: "
				"add it there and to run_spec.py's schema (tools/sim_benchmark/launch/schema.py)"), *Path);
		}
		return None;
	}

	/** What a benchmark uses for a setting the spec leaves out (the scripts' own values). */
	FString Unset(const FString& Setting)
	{
		static const TMap<FString, FString> Values = {
			{ TEXT("stack"), TEXT("own") }, { TEXT("strategy"), TEXT("trackdrive") },
			{ TEXT("laps"), TEXT("each mission's") }, { TEXT("timeout_s"), TEXT("each mission's") },
			{ TEXT("max_frames"), TEXT("all") }, { TEXT("cone_noise_m"), TEXT("0") },
			{ TEXT("gt_range_m"), TEXT("20") }, { TEXT("gt_hfov_deg"), TEXT("60") },
			{ TEXT("gt_min_range_m"), TEXT("0.5") }, { TEXT("gt_scan_period_ms"), TEXT("100") } };
		return Values.FindRef(Setting);
	}

	/** A setting's label and help: the registry's words, else its name and bench.yaml's help. */
	void Words(const FString& Bench, const FString& Name, const FString& ManifestHelp, FString& Label, FString& Help)
	{
		const FSpecField& F = SpecField(FString::Printf(TEXT("benchmarks.%s.settings.%s"), *Bench, *Name));
		Label = F.Label.IsEmpty() ? Human(Name) : F.Label;
		Help = F.Help.IsEmpty() ? ManifestHelp : F.Help;
	}

	/** The benchmark as a choice of what to test. */
	void BenchWords(const FString& Name, FString& Title, FString& About)
	{
		if (const TPair<FString, FString>* W = Registry().Benchmarks.Find(Name))
		{
			Title = W->Key;
			About = W->Value;
		}
	}

	/** "benchmarks.sim_bag.settings.max_frames: expected integer" as "max frames: expected integer". */
	FString Pretty(const FString& Error)
	{
		FString E = Error;
		if (E.StartsWith(TEXT("benchmarks.")))
		{
			int32 Dot = INDEX_NONE;
			E.RightChop(11).FindChar(TEXT('.'), Dot);
			if (Dot != INDEX_NONE) E = E.RightChop(11 + Dot + 1);
			E.RemoveFromStart(TEXT("settings."));
		}
		int32 Colon = INDEX_NONE;
		if (E.FindChar(TEXT(':'), Colon) && Colon > 0)
		{
			FString Label, Help;
			const FString Key = E.Left(Colon);
			if (Key.Contains(TEXT("."))) Label = Human(Key);   // boards.system, code.pipeline: not a setting
			else Words(TEXT("*"), Key, FString(), Label, Help);
			E = Label + E.RightChop(Colon);
		}
		return E;
	}

	FLinearColor StateColor(const FString& State)
	{
		if (State == TEXT("running")) return Good;
		if (State == TEXT("queued")) return Accent;
		if (State == TEXT("failed")) return Bad;
		if (State == TEXT("done")) return Ink;
		return Muted;   // cancelled
	}

	/** "2026-11-12T09:41:07+00:00" as local "09:41", or the date too when not today. */
	FString When(const FString& Iso)
	{
		FDateTime Utc;
		if (!FDateTime::ParseIso8601(*Iso, Utc)) return FString();
		const FDateTime Local = Utc + (FDateTime::Now() - FDateTime::UtcNow());
		return Local.GetDate() == FDateTime::Now().GetDate() ? Local.ToString(TEXT("%H:%M"))
			: Local.ToString(TEXT("%Y-%m-%d %H:%M"));
	}

	FString ToJson(const TSharedRef<FJsonObject>& O)
	{
		FString S;
		const TSharedRef<TJsonWriter<>> W = TJsonWriterFactory<>::Create(&S);
		FJsonSerializer::Serialize(O, W);
		return S;
	}

	TSharedPtr<FJsonObject> Copy(const TSharedPtr<FJsonObject>& O)
	{
		if (!O.IsValid()) return MakeShared<FJsonObject>();
		TSharedPtr<FJsonObject> Out;
		FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(ToJson(O.ToSharedRef())), Out);
		return Out.IsValid() ? Out : MakeShared<FJsonObject>();
	}

	/** A setting's value as a form field shows it; empty when unset. */
	FString FieldValue(const TSharedPtr<FJsonObject>& O, const FString& Key)
	{
		if (!O.IsValid() || !O->HasField(Key)) return FString();
		const TSharedPtr<FJsonValue> V = O->TryGetField(Key);
		if (!V.IsValid() || V->IsNull()) return FString();
		double N = 0.0;
		if (V->Type == EJson::Number && V->TryGetNumber(N))
		{
			return FMath::IsNearlyEqual(N, FMath::RoundToDouble(N)) && FMath::Abs(N) < 1e15
				? FString::Printf(TEXT("%lld"), (long long)FMath::RoundToDouble(N)) : FString::SanitizeFloat(N);
		}
		FString S;
		return V->TryGetString(S) ? S : FString();
	}

	/** What was typed into a field: a number when it is one and the setting is, else the
	 *  text, so the backend's check says what's wrong with it. Empty: unset (the default). */
	void SetTyped(const TSharedPtr<FJsonObject>& O, const FString& Key, const FString& Typed, const FString& Type)
	{
		const FString T = Typed.TrimStartAndEnd();
		if (T.IsEmpty()) { O->RemoveField(Key); return; }
		if ((Type == TEXT("integer") || Type == TEXT("number")) && T.IsNumeric())
		{
			O->SetNumberField(Key, FCString::Atod(*T));
			return;
		}
		O->SetStringField(Key, T);
	}

	TArray<FString> Strings(const TSharedPtr<FJsonObject>& O, const FString& Key)
	{
		TArray<FString> Out;
		const TArray<TSharedPtr<FJsonValue>>* L = nullptr;
		FString One;
		if (O.IsValid() && O->TryGetArrayField(Key, L)) for (const auto& V : *L) Out.Add(V->AsString());
		else if (O.IsValid() && O->TryGetStringField(Key, One)) Out.Add(One);
		return Out;
	}

	void SetStrings(const TSharedPtr<FJsonObject>& O, const FString& Key, const TArray<FString>& Values)
	{
		TArray<TSharedPtr<FJsonValue>> J;
		for (const FString& X : Values) J.Add(MakeShared<FJsonValueString>(X));
		O->SetArrayField(Key, J);
	}

	// Starts Command, detached, in a login shell in the repo (its paths relative to the repo).
	// On Windows in WSL's default distro: the benchmarks need Linux, and WSL sees the repo
	// under /mnt and Docker Desktop's engine. The script goes in results/.bench there, where
	// wsl.exe --cd (which takes the Windows path) finds it.
	bool LaunchInRepo(const FString& Repo, const TCHAR* Prefix, const FString& Command, FString& Error)
	{
		const FString Bench = FPaths::Combine(Repo, TEXT("tools/sim_benchmark/results/.bench"));
		IFileManager::Get().MakeDirectory(*Bench, true);
#if PLATFORM_WINDOWS
		const FString Exe = FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("SystemRoot")), TEXT("System32/wsl.exe"));
		if (!FPaths::FileExists(Exe))
		{
			Error = TEXT("WSL isn't installed, and the benchmarks run in it: install it (wsl --install) with Ubuntu, then try again.");
			return false;
		}
		const FString Name = FString(Prefix) + TEXT("windows.sh");
		const FString Script = FPaths::Combine(Bench, Name);
		const FString Body = TEXT("cd ../../../.. || exit 1\n") + Command + TEXT("\n");
		const FString Args = FString::Printf(TEXT("--cd \"%s\" -e bash -l %s"), *FPaths::ConvertRelativePathToFull(Bench), *Name);
#else
		// Through a script, as FFSDSStackStarter::Run does: CreateProc on Linux ignores the
		// working folder and splits its arguments on spaces.
		auto Quote = [](const FString& S) { return TEXT("'") + S.Replace(TEXT("'"), TEXT("'\\''")) + TEXT("'"); };
		const FString Exe = TEXT("/bin/bash");
		const FString Script = FPaths::CreateTempFilename(FPlatformProcess::UserTempDir(), Prefix, TEXT(".sh"));
		const FString Body = FString::Printf(TEXT("cd %s || exit 1\n%s\n"), *Quote(Repo), *Command);
		const FString Args = FString::Printf(TEXT("-l \"%s\""), *Script);
#endif
		if (!FFileHelper::SaveStringToFile(Body, *Script, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			Error = FString::Printf(TEXT("Couldn't write %s."), *Script);
			return false;
		}
		FProcHandle H = FPlatformProcess::CreateProc(*Exe, *Args,
			/*bLaunchDetached=*/true, /*bLaunchHidden=*/true, /*bLaunchReallyHidden=*/true, nullptr, 0, nullptr, nullptr);
		if (!H.IsValid())
		{
			Error = FString::Printf(TEXT("Couldn't start %s."), *Exe);
			return false;
		}
		FPlatformProcess::CloseProc(H);
		return true;
	}

#if PLATFORM_WINDOWS
	// Starts `python <Args>` with Windows' own Python, detached and hidden, in the repo's
	// tools/sim_benchmark, its stderr appended to results/.bench/<LogName>.
	bool LaunchWindowsPython(const FString& Repo, const FString& Args, const TCHAR* LogName, FString& Error)
	{
		const FString Dir = FPaths::ConvertRelativePathToFull(FPaths::Combine(Repo, TEXT("tools/sim_benchmark")));
		IFileManager::Get().MakeDirectory(*FPaths::Combine(Dir, TEXT("results/.bench")), true);
		FString WinDir = Dir;
		FPaths::MakePlatformFilename(WinDir);
		// Backslashes: cmd.exe reads a "/" in its own path as a switch ("the syntax is incorrect").
		FString Exe = FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("SystemRoot")), TEXT("System32/cmd.exe"));
		FPaths::MakePlatformFilename(Exe);
		// cmd /s /c "...": the outer quotes go, the inner ones (the folder) stay.
		const FString CmdArgs = FString::Printf(TEXT("/s /c \"cd /d \"%s\" && python %s > nul 2>> results\\.bench\\%s\""),
			*WinDir, *Args, LogName);
		FProcHandle H = FPlatformProcess::CreateProc(*Exe, *CmdArgs,
			/*bLaunchDetached=*/true, /*bLaunchHidden=*/true, /*bLaunchReallyHidden=*/true, nullptr, 0, nullptr, nullptr);
		if (!H.IsValid())
		{
			Error = FString::Printf(TEXT("Couldn't start %s."), *Exe);
			return false;
		}
		FPlatformProcess::CloseProc(H);
		return true;
	}
#endif
}

void SFSDSBenchPage::Construct(const FArguments& InArgs)
{
	IsActive = InArgs._IsActive;
	Client = InArgs._Client;
	Draft = MakeShared<FJsonObject>();

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(BenchUi::White())
		.BorderBackgroundColor(BenchUi::Page)
		.Padding(FMargin(16.f, 12.f))
		[
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(STextBlock).Text(LOCTEXT("Title", "Benchmarks"))
				.Font(BenchUi::Font(20, TEXT("Title"))).ColorAndOpacity(BenchUi::Ink)
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(24, 0, 4, 0)
			[
				BenchUi::Choice(LOCTEXT("TabRun", "Run"), [this]() { return Tab == 0; }, [this]() { Tab = 0; },
					LOCTEXT("TabRunTip", "What to test, and the queue."), true, 12)
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				BenchUi::Choice(TAttribute<FText>::CreateLambda([this]()
					{
						// a part this run needs that isn't ready: say so on the tab
						for (const FString& P : Needs()) if (BoxState(P) == EBox::NotNow || BoxState(P) == EBox::Never) return LOCTEXT("TabSetupWarn", "Setup  (!)");
						return LOCTEXT("TabSetup", "Setup");
					}),
					[this]() { return Tab == 1; }, [this]() { Tab = 1; },
					LOCTEXT("TabSetupTip", "The components a run uses: their versions, where the pipeline runs, and what this machine can run."), true, 12)
			]
			+ SHorizontalBox::Slot().FillWidth(1.f)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				BenchUi::Button(LOCTEXT("Refresh", "Refresh"), BenchUi::PlainBtn, [this]()
				{
					FetchPresets();
					FetchManifest();
					FetchRig();
					FetchQueue();
					CheckMachine();
				})
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
		[
			BenchUi::Small(LOCTEXT("About", "Measured runs of a version of the code, kept to compare with others."))
		]
		+ SVerticalBox::Slot().FillHeight(1.f).Padding(0, 10, 0, 0)
		[
			SNew(SWidgetSwitcher)
			.WidgetIndex_Lambda([this]() { return Tab; })
			+ SWidgetSwitcher::Slot()
			[
			SNew(SHorizontalBox)
			// ---- the run: what, how, then what will run next to Queue ----------
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().FillHeight(1.f)
				[
					SNew(SScrollBox)
					+ SScrollBox::Slot()
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
						[
							BenchUi::Heading(FText::FromString(BenchUi::SpecField(TEXT("benchmarks")).Label.ToUpper()))
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SAssignNew(PresetBox, SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(4.f, 4.f))
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
						[
							SAssignNew(OwnBox, SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(4.f, 4.f))
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
						[
							SNew(STextBlock)
							.Text_Lambda([this]()
							{
								if (!PresetsNote.IsEmpty()) return FText::FromString(PresetsNote);
								const FPreset* P = Chosen();
								return FText::FromString(!P ? FString() : !P->Error.IsEmpty() ? P->Error : P->About);
							})
							.ColorAndOpacity_Lambda([this]()
							{
								const FPreset* P = Chosen();
								return FSlateColor(!PresetsNote.IsEmpty() || (P && !P->Error.IsEmpty()) ? BenchUi::Bad : BenchUi::Muted);
							})
							.Font(BenchUi::Font(9)).AutoWrapText(true)
						]
						+ SVerticalBox::Slot().AutoHeight() [ SAssignNew(FormBox, SVerticalBox) ]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 10, 0, 0)
				[
					SNew(SBorder)
					.BorderImage(BenchUi::White())
					.BorderBackgroundColor(BenchUi::Card)
					.Padding(FMargin(14.f, 10.f))
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
							[
								SNew(STextBlock)
								.Text_Lambda([this]()
								{
									if (!HasBenchmarks()) return LOCTEXT("PickWhat", "Pick what to test.");
									if (!bManifestKnown || !ManifestError.IsEmpty()) return LOCTEXT("AsIs", "The preset, as it is.");
									if (CheckDueAt > 0.0 || !bChecked) return LOCTEXT("Checking", "Checking...");
									if (!bCheckOk) return LOCTEXT("NotReady", "Not ready to queue:");
									const FRunner* Run = CurrentRunner();
									const FText On = bRunner ? FText::FromString(Run ? Run->Name : FString(TEXT("the runner"))) : LOCTEXT("OnLocal", "this machine");
									const FText What = !CanPickPipeline()
										? FText::Format(LOCTEXT("Runs", "{0} {0}|plural(one=run,other=runs) on {1}"), FText::AsNumber(CheckRuns), On)
										: FText::Format(LOCTEXT("RunsWhere", "{0} {0}|plural(one=run,other=runs) on {1}, pipeline on {2}"),
											FText::AsNumber(CheckRuns), On,
											PipelineOn() == BenchUi::OnPanda ? LOCTEXT("WherePanda", "the LattePanda") : LOCTEXT("WherePc", "this PC"));
									return !bRunner || Estimate.IsEmpty() ? What
										: FText::Format(LOCTEXT("Takes", "{0}, {1}"), What, FText::FromString(Estimate));
								})
								.ColorAndOpacity_Lambda([this]()
								{
									const bool bBad = HasBenchmarks() && bManifestKnown && ManifestError.IsEmpty() && CheckDueAt <= 0.0 && bChecked && !bCheckOk;
									return FSlateColor(bBad ? BenchUi::Bad : BenchUi::Ink);
								})
								.Font(BenchUi::Font(14, TEXT("Bold")))
							]
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8, 0, 10, 0)
							[
								SAssignNew(TargetBox, SHorizontalBox)
							]
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
							[
								SNew(SButton)
								.IsFocusable(false)
								.ButtonStyle(&FSDSTheme::GoldButton())
								.ContentPadding(FMargin(18.f, 9.f))
								.IsEnabled_Lambda([this]() { return CanQueue(); })
								.OnClicked_Lambda([this]() { Launch(); return FReply::Handled(); })
								[
									SNew(STextBlock)
									.Text_Lambda([this]() { return bLaunching ? LOCTEXT("Queueing", "QUEUEING...") : LOCTEXT("QueueIt", "QUEUE"); })
									.Font(BenchUi::Font(13, TEXT("Bold"))).ColorAndOpacity(FSlateColor::UseForeground())
								]
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
						[
							SNew(STextBlock)
							.Text_Lambda([this]()
							{
								TArray<FString> Out;
								const FString Never = NeverHere();
								if (!Never.IsEmpty()) Out.Add(FString::Printf(TEXT("%s can't run it: %s."), bRunner && CurrentRunner() ? *CurrentRunner()->Name : TEXT("This machine"), *Never));
								if (bChecked && CheckDueAt <= 0.0 && HasBenchmarks())
								{
									if (bCheckOk) Out.Add(FString::Join(CheckLines, TEXT("   ·   ")));
									else for (const FString& E : CheckErrors) Out.Add(BenchUi::Pretty(E));
								}
								return FText::FromString(FString::Join(Out, TEXT("\n")));
							})
							.ColorAndOpacity_Lambda([this]() { return FSlateColor(bCheckOk && NeverHere().IsEmpty() ? BenchUi::Muted : BenchUi::Bad); })
							.Font(BenchUi::Font(10)).AutoWrapText(true)
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
						[
							SNew(STextBlock)
							.Text_Lambda([this]()
							{
								TArray<FString> From = ChosenOverrides;
								if (Draft->HasField(TEXT("pipeline")) || Draft->HasField(TEXT("sweep"))) From.Insert(TEXT("the preset's own"), 0);
								return FText::FromString(TEXT("With parameter changes: ") + FString::Join(From, TEXT(", ")));
							})
							.Visibility_Lambda([this]()
							{
								return ChosenOverrides.Num() > 0 || Draft->HasField(TEXT("pipeline")) || Draft->HasField(TEXT("sweep"))
									? EVisibility::Visible : EVisibility::Collapsed;
							})
							.ColorAndOpacity(BenchUi::Accent).Font(BenchUi::Font(10, TEXT("Bold"))).AutoWrapText(true)
						]
						+ SVerticalBox::Slot().AutoHeight() [ SAssignNew(BwBox, SVerticalBox) ]
						+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
						[
							SNew(STextBlock)
							.Text_Lambda([this]() { return FText::FromString(Note); })
							.Visibility_Lambda([this]() { return Note.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
							.ColorAndOpacity_Lambda([this]() { return FSlateColor(bNoteError ? BenchUi::Bad : BenchUi::Accent); })
							.Font(BenchUi::Font(10, TEXT("Bold"))).AutoWrapText(true)
						]
					]
				]
			]
			// ---- this machine and the queue -------------------------------------
			+ SHorizontalBox::Slot().AutoWidth().Padding(18, 0, 0, 0)
			[
				SNew(SBox).WidthOverride(BenchUi::SideW)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6) [ BenchUi::Heading(LOCTEXT("Queue", "QUEUE")) ]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
						[
							SNew(STextBlock)
							.Text_Lambda([this]()
							{
								if (!bQueueKnown) return LOCTEXT("QueueUnknown", "Asking the backend...");
								if (bWorkerAlive && bWorkerStopping) return LOCTEXT("WorkerStopping", "Stopping once no spec is running.");
								if (bWorkerAlive) return LOCTEXT("Worker", "Worker running: queued specs run one at a time.");
								if (FPlatformTime::Seconds() < WorkerStartingUntil) return LOCTEXT("WorkerStarting", "Starting the worker...");
								return LOCTEXT("NoWorker", "No worker: queued specs wait until you start it.");
							})
							.ToolTipText_Lambda([this]()
							{
								return bWorkerAlive ? FText::Format(LOCTEXT("WorkerTip", "On {0}, pid {1}"), FText::FromString(WorkerHost),
									FText::AsNumber(WorkerPid, &FNumberFormattingOptions::DefaultNoGrouping())) : FText::GetEmpty();
							})
							.ColorAndOpacity_Lambda([this]() { return FSlateColor(!bQueueKnown ? BenchUi::Muted : bWorkerAlive ? BenchUi::Good : BenchUi::Accent); })
							.Font(BenchUi::Font(10, TEXT("Bold"))).AutoWrapText(true)
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8, 0, 0, 0)
						[
							BenchUi::Button(TAttribute<FText>::CreateLambda([this]()
								{
									return bWorkerAlive ? (bWorkerStopping ? LOCTEXT("Stopping", "Stopping...") : LOCTEXT("StopWorker", "Stop worker"))
										: LOCTEXT("StartWorker", "Start worker");
								}),
								BenchUi::PlainBtn,
								[this]() { if (bWorkerAlive) StopWorker(); else StartWorker(); },
								TAttribute<bool>::CreateLambda([this]()
								{
									if (!bQueueKnown || !Client.IsValid()) return false;
									if (bWorkerAlive) return !bWorkerStopping;
									return FPlatformTime::Seconds() >= WorkerStartingUntil && !RepoDir().IsEmpty();
								}))
						]
					]
					+ SVerticalBox::Slot().FillHeight(1.f)
					[
						SNew(SScrollBox)
						+ SScrollBox::Slot() [ SAssignNew(QueueList, SVerticalBox) ]
					]
				]
			]
			]
			// ---- the setup: components and this machine ------------------------
			+ SWidgetSwitcher::Slot()
			[
				SNew(SScrollBox)
				+ SScrollBox::Slot() [ SAssignNew(SetupBox, SVerticalBox) ]
			]
		]
		]
	];

	RebuildForm();
	RebuildTarget();
	RegisterActiveTimer(0.25f, FWidgetActiveTimerDelegate::CreateSP(this, &SFSDSBenchPage::Poll));
}

// ---------------------------------------------------------------------------
// The draft spec

TSharedPtr<FJsonObject> SFSDSBenchPage::BenchObj(const FString& Bench, bool bCreate) const
{
	const TSharedPtr<FJsonObject>* All = nullptr;
	TSharedPtr<FJsonObject> Benchmarks;
	if (Draft->TryGetObjectField(TEXT("benchmarks"), All)) Benchmarks = *All;
	else if (bCreate)
	{
		Benchmarks = MakeShared<FJsonObject>();
		Draft->SetObjectField(TEXT("benchmarks"), Benchmarks);
	}
	if (!Benchmarks.IsValid()) return nullptr;
	const TSharedPtr<FJsonObject>* One = nullptr;
	if (Benchmarks->TryGetObjectField(Bench, One)) return *One;
	// "benchmarks: {missions: }" (null in YAML) is the benchmark with its defaults
	if (Benchmarks->HasField(Bench) || bCreate)
	{
		const TSharedPtr<FJsonObject> New = MakeShared<FJsonObject>();
		Benchmarks->SetObjectField(Bench, New);
		return New;
	}
	return nullptr;
}

bool SFSDSBenchPage::HasBenchmarks() const
{
	const TSharedPtr<FJsonObject>* All = nullptr;
	return Draft->TryGetObjectField(TEXT("benchmarks"), All) && (*All)->Values.Num() > 0;
}

TSharedPtr<FJsonObject> SFSDSBenchPage::SettingsObj(const FString& Bench, bool bCreate) const
{
	const TSharedPtr<FJsonObject> B = BenchObj(Bench, bCreate);
	if (!B.IsValid()) return nullptr;
	const TSharedPtr<FJsonObject>* S = nullptr;
	if (B->TryGetObjectField(TEXT("settings"), S)) return *S;
	if (!bCreate) return nullptr;
	const TSharedPtr<FJsonObject> New = MakeShared<FJsonObject>();
	B->SetObjectField(TEXT("settings"), New);
	return New;
}

TArray<FString> SFSDSBenchPage::CsvSetting(const FString& Bench, const FString& Setting) const
{
	TArray<FString> Out;
	BenchUi::FieldValue(SettingsObj(Bench), Setting).ParseIntoArray(Out, TEXT(","));
	for (FString& V : Out) V.TrimStartAndEndInline();
	return Out;
}

void SFSDSBenchPage::SetCsvSetting(const FString& Bench, const FString& Setting, const TArray<FString>& Values)
{
	const TSharedPtr<FJsonObject> S = SettingsObj(Bench, true);
	if (Values.Num() == 0) S->RemoveField(Setting);
	else S->SetStringField(Setting, FString::Join(Values, TEXT(",")));
	Edited();
}

void SFSDSBenchPage::Edited()
{
	bEdited = true;
	CheckDueAt = FPlatformTime::Seconds() + BenchUi::CheckAfterS;
}

FString SFSDSBenchPage::SpecName() const
{
	if (bNameTouched) return DraftName;
	if (!AutoName.IsEmpty()) return AutoName;
	// Until the backend names it.
	const FPreset* P = Chosen();
	if (!P) return TEXT("custom run");
	return bEdited ? P->Title + TEXT(" (changed)") : P->Title;
}

void SFSDSBenchPage::FetchName()
{
	const FPreset* P = Chosen();
	if (!Client.IsValid() || !P) return;
	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetObjectField(TEXT("spec"), BuildSpec());
	Body->SetStringField(TEXT("check"), P->bOwn ? P->Title : P->Name);
	if (P->Spec.IsValid()) Body->SetObjectField(TEXT("base"), P->Spec);
	const int32 Serial = CheckSerial;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Post(TEXT("/api/bench/name"), Body, [Weak, Serial](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		const TSharedPtr<FJsonObject> O = R.Object();
		if (Self.IsValid() && Serial == Self->CheckSerial && R.Ok() && O.IsValid()) O->TryGetStringField(TEXT("name"), Self->AutoName);
	});
}

void SFSDSBenchPage::FetchEstimate()
{
	Estimate.Reset();
	const FPreset* P = Chosen();
	if (!Client.IsValid() || !P || !bRunner || !bBwSignedIn) return;
	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetObjectField(TEXT("spec"), BuildSpec());
	Body->SetNumberField(TEXT("runner"), RunnerId);
	Body->SetStringField(TEXT("check"), P->Name);
	const int32 Serial = CheckSerial;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Post(TEXT("/api/bench/benchweb/estimate"), Body, [Weak, Serial](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		const TSharedPtr<FJsonObject> O = R.Object();
		if (!Self.IsValid() || Serial != Self->CheckSerial || !R.Ok() || !O.IsValid()) return;
		double Secs = 0.0;
		const bool bAll = O->TryGetNumberField(TEXT("expected_s"), Secs);
		if (!bAll && !O->TryGetNumberField(TEXT("at_least_s"), Secs)) return;
		if (Secs < 1.0) return;
		const int32 Min = FMath::Max(1, FMath::RoundToInt(Secs / 60.0));
		const FString Time = Min < 60 ? FString::Printf(TEXT("%d min"), Min) : FString::Printf(TEXT("%d h %02d min"), Min / 60, Min % 60);
		Self->Estimate = (bAll ? TEXT("about ") : TEXT("at least ")) + Time;
	});
}

void SFSDSBenchPage::FillBags()
{
	for (const FBench& B : Benches)
	{
		const TArray<FString>* Have = BagsByKind.Find(B.Bags);
		const TSharedPtr<FJsonObject> O = BenchObj(B.Name);
		if (!O.IsValid() || !Have || Have->Num() == 0 || BenchUi::Strings(O, TEXT("bags")).Num() > 0) continue;
		FString All;
		if (O->TryGetStringField(TEXT("bags"), All) && !All.IsEmpty()) continue;
		BenchUi::SetStrings(O, TEXT("bags"), { (*Have)[0] });   // newest first
	}
}

TSharedRef<FJsonObject> SFSDSBenchPage::BuildSpec() const
{
	const TSharedPtr<FJsonObject> S = BenchUi::Copy(Draft);
	S->SetStringField(TEXT("name"), SpecName());
	if (ChosenOverrides.Num() > 0)
	{
		const TSharedPtr<FJsonObject>* Have = nullptr;
		const TSharedPtr<FJsonObject> Pipeline = S->TryGetObjectField(TEXT("pipeline"), Have) ? *Have : MakeShared<FJsonObject>();
		// in the order they were picked: a later file wins, as run_spec.py merges files
		for (const FString& Name : ChosenOverrides)
		{
			const FOverride* O = Overrides.FindByPredicate([&Name](const FOverride& X) { return X.Name == Name; });
			if (!O || !O->Pipeline.IsValid()) continue;
			for (const auto& Comp : O->Pipeline->Values)
			{
				const TSharedPtr<FJsonObject>* Params = nullptr;
				if (!Comp.Value.IsValid() || !Comp.Value->TryGetObject(Params)) continue;
				const FString Key(*Comp.Key);
				const TSharedPtr<FJsonObject>* Existing = nullptr;
				const TSharedPtr<FJsonObject> Into = Pipeline->TryGetObjectField(Key, Existing) ? *Existing : MakeShared<FJsonObject>();
				for (const auto& P : (*Params)->Values) Into->SetField(FString(*P.Key), P.Value);
				Pipeline->SetObjectField(Key, Into);
			}
		}
		S->SetObjectField(TEXT("pipeline"), Pipeline);
	}
	return S.ToSharedRef();
}

bool SFSDSBenchPage::CanPickPipeline() const
{
	for (const FBench& B : Benches)
	{
		if (HasBench(B.Name) && B.Settings.ContainsByPredicate([](const FSetting& S) { return S.Name == BenchUi::PipelineOnSetting; }))
		{
			return true;
		}
	}
	return false;
}

FString SFSDSBenchPage::PipelineOn() const
{
	for (const FBench& B : Benches)
	{
		if (!HasBench(B.Name)) continue;
		const FString V = BenchUi::FieldValue(SettingsObj(B.Name), BenchUi::PipelineOnSetting);
		if (!V.IsEmpty()) return V;
	}
	return BenchUi::OnThisPc;
}

void SFSDSBenchPage::SetPipelineOn(const FString& Where)
{
	for (const FBench& B : Benches)
	{
		if (!HasBench(B.Name) || !B.Settings.ContainsByPredicate([](const FSetting& S) { return S.Name == BenchUi::PipelineOnSetting; })) continue;
		const TSharedPtr<FJsonObject> S = SettingsObj(B.Name, true);
		if (Where == BenchUi::OnThisPc) S->RemoveField(BenchUi::PipelineOnSetting);   // the default
		else S->SetStringField(BenchUi::PipelineOnSetting, Where);
	}
	Edited();
}

void SFSDSBenchPage::PickPreset(const FString& Name)
{
	PresetName = Name;
	const FPreset* P = Chosen();
	Draft = BenchUi::Copy(P ? P->Spec : nullptr);
	Draft->RemoveField(TEXT("name"));   // SpecName() names it
	bEdited = false;
	AutoName.Reset();
	Estimate.Reset();
	bNameTouched = false;
	DraftName.Reset();
	bTracksOpen = false;
	ChosenOverrides.Reset();   // parameter changes belong to the test they were picked for
	CheckDueAt = FPlatformTime::Seconds();   // check the preset as it is
	bChecked = false;
	FillBags();
	RebuildForm();
}

// ---------------------------------------------------------------------------
// The form

void SFSDSBenchPage::RebuildSetup()
{
	if (!SetupBox.IsValid()) return;
	SetupBox->ClearChildren();
	SetupBox->AddSlot().AutoHeight().Padding(0, 0, 0, 10)
	[
		BenchUi::Small(LOCTEXT("SetupHint", "What a run uses, apart from what it tests: the version of each component, where the "
			"pipeline runs, and whether this machine can run it now. It applies to the run on the Run tab."))
	];
	SetupText.Reset();
	SetupBox->AddSlot().AutoHeight() [ MakeComponents() ];
	if (!PickerRepo.IsEmpty()) SetupBox->AddSlot().AutoHeight().Padding(0, 12, 0, 0) [ MakePicker() ];
}

void SFSDSBenchPage::RebuildForm()
{
	RebuildSetup();
	if (!FormBox.IsValid()) return;
	FormBox->ClearChildren();
	FieldText.Reset();

	if (!bManifestKnown || !ManifestError.IsEmpty())
	{
		FormBox->AddSlot().AutoHeight().Padding(0, 14, 0, 0)
		[
			BenchUi::Small(ManifestError.IsEmpty() ? LOCTEXT("ManifestWait", "Asking the backend what a run can set...")
				: FText::Format(LOCTEXT("ManifestErr", "The preset runs as it is: changing it needs the backend's "
					"benchmark list, and {0}"), FText::FromString(ManifestError)),
				ManifestError.IsEmpty() ? BenchUi::Muted : BenchUi::Bad)
		];
		return;
	}

	// The test's benchmarks, the missions first.
	TArray<const FBench*> Shown;
	for (const FBench& B : Benches) if (B.Name == BenchUi::Missions && HasBench(B.Name)) Shown.Add(&B);
	for (const FBench& B : Benches) if (B.Name != BenchUi::Missions && HasBench(B.Name)) Shown.Add(&B);
	if (Shown.Num() == 0) return;
	auto Title = [this, &Shown](const FBench& B)
	{
		if (Shown.Num() < 2) return;
		FString Name = B.Title, About = B.Description;
		BenchUi::BenchWords(B.Name, Name, About);
		FormBox->AddSlot().AutoHeight().Padding(0, 14, 0, 0) [ BenchUi::Heading(FText::FromString(Name.ToUpper())) ];
	};
	for (const FBench* B : Shown)
	{
		Title(*B);
		AddBenchRows(*B);
	}
	FormBox->AddSlot().AutoHeight().Padding(0, 8, 0, 0)
	[
		BenchUi::Row(BenchUi::SpecField(TEXT("name")).Label, BenchUi::SpecField(TEXT("name")).Help,
			SNew(SBox).HAlign(HAlign_Left)
			[
				SNew(SEditableTextBox)
				.MinDesiredWidth(320.f)
				.Text_Lambda([this]() { return FText::FromString(SpecName()); })
				.OnTextChanged_Lambda([this](const FText& T)
				{
					if (T.ToString() == SpecName()) return;
					DraftName = T.ToString();
					bNameTouched = !DraftName.IsEmpty();
				})
				.Font(BenchUi::Font(10))
			])
	];
	FormBox->AddSlot().AutoHeight().HAlign(HAlign_Left).Padding(0, 14, 0, 0)
	[
		BenchUi::Choice(bMoreOpen ? LOCTEXT("Fewer", "Hide the other settings") : LOCTEXT("More", "More settings"),
			[]() { return false; },
			[this]() { bMoreOpen = !bMoreOpen; RebuildForm(); })
	];
	if (!bMoreOpen) return;
	for (const FBench* B : Shown)
	{
		Title(*B);
		AddMoreRows(*B);
	}
	FormBox->AddSlot().AutoHeight().Padding(0, 8, 0, 0) [ MakeOverridesRow() ];
}

void SFSDSBenchPage::AddBenchRows(const FBench& B)
{
	auto Add = [this](TSharedRef<SWidget> W) { FormBox->AddSlot().AutoHeight().Padding(0, 8, 0, 0) [ W ]; };
	auto F = [&B](const FString& Rest) -> const BenchUi::FSpecField& { return BenchUi::SpecField(TEXT("benchmarks.") + B.Name + TEXT(".") + Rest); };

	if (B.Name == BenchUi::Missions)
	{
		if (B.Settings.ContainsByPredicate([](const FSetting& S) { return S.Name == BenchUi::Missions; }))
		{
			Add(MakeMissionsRow(B));
		}
		if (B.Settings.ContainsByPredicate([](const FSetting& S) { return S.Name == TEXT("tracks"); }))
		{
			Add(MakeTracksRow(B));
		}
		if (B.Settings.ContainsByPredicate([](const FSetting& S) { return S.Name == TEXT("repeats"); }))
		{
			Add(MakeCountRow(B, TEXT("repeats"), F(TEXT("settings.repeats")).Label, F(TEXT("settings.repeats")).Help));
		}
		if (B.Settings.ContainsByPredicate([](const FSetting& S) { return S.Name == TEXT("start_noise"); }))
		{
			const FString N = B.Name;
			Add(BenchUi::Row(F(TEXT("settings.start_noise")).Label, F(TEXT("settings.start_noise")).Help,
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
				[
					BenchUi::Choice(LOCTEXT("No", "No"), [this, N]() { bool V = false; const auto O = SettingsObj(N); return !(O.IsValid() && O->TryGetBoolField(TEXT("start_noise"), V) && V); },
						[this, N]() { SettingsObj(N, true)->RemoveField(TEXT("start_noise")); Edited(); })
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					BenchUi::Choice(LOCTEXT("Yes", "Yes"), [this, N]() { bool V = false; const auto O = SettingsObj(N); return O.IsValid() && O->TryGetBoolField(TEXT("start_noise"), V) && V; },
						[this, N]() { SettingsObj(N, true)->SetBoolField(TEXT("start_noise"), true); Edited(); })
				]));
		}
	}
	else if (!B.Bags.IsEmpty())
	{
		Add(MakeBagsRow(B));
	}
}

void SFSDSBenchPage::AddMoreRows(const FBench& B)
{
	auto Add = [this](TSharedRef<SWidget> W) { FormBox->AddSlot().AutoHeight().Padding(0, 8, 0, 0) [ W ]; };
	auto F = [&B](const FString& Rest) -> const BenchUi::FSpecField& { return BenchUi::SpecField(TEXT("benchmarks.") + B.Name + TEXT(".") + Rest); };
	const bool bMissions = B.Name == BenchUi::Missions;
	if (B.Parts.Num() > 0) Add(MakePartsRow(B));
	Add(MakeCountRow(B, FString(), F(TEXT("repeats")).Label, F(TEXT("repeats")).Help));
	for (const FSetting& S : B.Settings)
	{
		// shown above, or in the Setup tab's Pipeline box
		if (S.Name == BenchUi::PipelineOnSetting) continue;
		if (bMissions && (S.Name == BenchUi::Missions || S.Name == TEXT("tracks") || S.Name == TEXT("repeats") || S.Name == TEXT("start_noise"))) continue;
		// The LattePanda's commands matter only when the pipeline runs there.
		if (F(TEXT("settings.") + S.Name).Needs == TEXT("latte_panda"))
		{
			Add(SNew(SBox)
				.Visibility_Lambda([this]() { return PipelineOn() == BenchUi::OnPanda ? EVisibility::Visible : EVisibility::Collapsed; })
				[ MakeSettingRow(B, S) ]);
			continue;
		}
		Add(MakeSettingRow(B, S));
	}
}

TSharedRef<SWidget> SFSDSBenchPage::MakeMissionsRow(const FBench& B)
{
	// All lit: every mission (the setting unset).
	const FString N = B.Name;
	auto Lit = [this, N]()
	{
		TArray<FString> L = CsvSetting(N, BenchUi::Missions);
		return L.Num() == 0 || L.Contains(TEXT("all")) ? Missions : L;
	};
	TSharedRef<SWrapBox> W = BenchUi::Wrap();
	for (const FString& M : Missions)
	{
		W->AddSlot()
		[
			BenchUi::Choice(FText::FromString(M), [Lit, M]() { return Lit().Contains(M); },
				[this, Lit, N, M]()
				{
					TArray<FString> L = Lit();
					if (L.Remove(M) == 0) L.Add(M);
					if (L.Num() == 0) return;   // at least one
					SetCsvSetting(N, BenchUi::Missions, L.Num() == Missions.Num() ? TArray<FString>() : L);
				})
		];
	}
	const BenchUi::FSpecField& F = BenchUi::SpecField(TEXT("benchmarks.") + N + TEXT(".settings.missions"));
	return BenchUi::Row(F.Label, F.Help, W);
}

TSharedRef<SWidget> SFSDSBenchPage::MakeTracksRow(const FBench& B)
{
	const FString N = B.Name;
	// Which tracks "each mission's own" are, for the missions that are lit.
	auto OwnText = [this, N]()
	{
		TArray<FString> Lit = CsvSetting(N, BenchUi::Missions);
		if (Lit.Num() == 0 || Lit.Contains(TEXT("all"))) Lit = Missions;
		TArray<FString> Lines;
		for (const FString& M : Lit)
		{
			const TArray<FString>* Own = MissionTracks.Find(M);
			TArray<FString> Names;
			for (const FString& T : Own ? *Own : TArray<FString>()) Names.Add(T.EndsWith(TEXT(".csv")) ? T.LeftChop(4) : T);
			Lines.Add(FString::Printf(TEXT("%s: %s"), *M, Names.Num() ? *FString::Join(Names, TEXT(", ")) : TEXT("?")));
		}
		return FText::FromString(FString::Join(Lines, TEXT("\n")));
	};
	const BenchUi::FSpecField& F = BenchUi::SpecField(TEXT("benchmarks.") + N + TEXT(".settings.tracks"));
	const bool bChosen = CsvSetting(N, TEXT("tracks")).Num() > 0;
	if (!bChosen && !bTracksOpen)
	{
		return BenchUi::Row(F.Label, FString(),
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock).Text(LOCTEXT("OwnTracksText", "Each mission on its own tracks:")).Font(BenchUi::Font(10)).ColorAndOpacity(BenchUi::Ink)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(10, 2, 0, 6)
			[
				SNew(STextBlock).Text_Lambda(OwnText).Font(BenchUi::Font(9)).ColorAndOpacity(BenchUi::Muted).AutoWrapText(true)
			]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left)
			[
				BenchUi::Button(LOCTEXT("ChooseTracks", "Use other tracks"), BenchUi::PlainBtn, [this]() { bTracksOpen = true; RebuildForm(); })
			]);
	}
	TSharedRef<SWrapBox> W = BenchUi::Wrap();
	W->AddSlot()
	[
		BenchUi::Choice(LOCTEXT("OwnTracks", "Back to each mission's own"), [this, N]() { return CsvSetting(N, TEXT("tracks")).Num() == 0; },
			[this, N]() { SetCsvSetting(N, TEXT("tracks"), {}); bTracksOpen = false; RebuildForm(); })
	];
	for (const FString& T : TrackNames)
	{
		W->AddSlot()
		[
			BenchUi::Choice(FText::FromString(T.EndsWith(TEXT(".csv")) ? T.LeftChop(4) : T),
				[this, N, T]() { return CsvSetting(N, TEXT("tracks")).Contains(T); },
				[this, N, T]()
				{
					TArray<FString> L = CsvSetting(N, TEXT("tracks"));
					if (L.Remove(T) == 0) L.Add(T);
					SetCsvSetting(N, TEXT("tracks"), L);
				})
		];
	}
	return BenchUi::Row(F.Label, F.Help,
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight() [ W ]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			BenchUi::Small(TAttribute<FText>::CreateLambda([OwnText]()
			{
				return FText::Format(LOCTEXT("OwnWere", "Their own would be:\n{0}"), OwnText());
			}))
		]);
}

TSharedRef<SWidget> SFSDSBenchPage::MakeBagsRow(const FBench& B)
{
	const FString N = B.Name;
	const TArray<FString>* Have = BagsByKind.Find(B.Bags);
	const BenchUi::FSpecField& F = BenchUi::SpecField(TEXT("benchmarks.") + N + TEXT(".bags"));
	if (!Have || Have->Num() == 0)
	{
		return BenchUi::Row(F.Label, FString(), BenchUi::Small(
			LOCTEXT("NoBags", "No recorded bags yet: record a run with Record a bag (Drive, Autonomous), or tools/sim_benchmark/capture_benchmark_bag.py."),
			BenchUi::Bad));
	}
	auto IsAll = [this, N]()
	{
		const TSharedPtr<FJsonObject> O = BenchObj(N);
		FString S;
		return O.IsValid() && O->TryGetStringField(TEXT("bags"), S) && S == TEXT("all");
	};
	TSharedRef<SWrapBox> W = BenchUi::Wrap();
	W->AddSlot()
	[
		BenchUi::Choice(LOCTEXT("AllBags", "All"), IsAll, [this, N]() { BenchObj(N, true)->SetStringField(TEXT("bags"), TEXT("all")); Edited(); })
	];
	for (const FString& Bag : *Have)
	{
		W->AddSlot()
		[
			BenchUi::Choice(FText::FromString(Bag), [this, IsAll, N, Bag]() { return !IsAll() && BenchUi::Strings(BenchObj(N), TEXT("bags")).Contains(Bag); },
				[this, IsAll, N, Bag]()
				{
					TArray<FString> L = IsAll() ? TArray<FString>() : BenchUi::Strings(BenchObj(N), TEXT("bags"));
					if (L.Remove(Bag) == 0) L.Add(Bag);
					BenchUi::SetStrings(BenchObj(N, true), TEXT("bags"), L);
					Edited();
				})
		];
	}
	return BenchUi::Row(F.Label, F.Help, W);
}

TSharedRef<SWidget> SFSDSBenchPage::MakePartsRow(const FBench& B)
{
	// All lit: every part (no "only").
	const FString N = B.Name;
	const TArray<FString> All = B.Parts;
	auto Lit = [this, N, All]() { TArray<FString> L = BenchUi::Strings(BenchObj(N), TEXT("only")); return L.Num() == 0 ? All : L; };
	TSharedRef<SWrapBox> W = BenchUi::Wrap();
	for (const FString& Part : All)
	{
		W->AddSlot()
		[
			BenchUi::Choice(FText::FromString(BenchUi::Human(Part)), [Lit, Part]() { return Lit().Contains(Part); },
				[this, Lit, N, Part, All]()
				{
					TArray<FString> L = Lit();
					if (L.Remove(Part) == 0) L.Add(Part);
					if (L.Num() == 0) return;   // at least one
					const TSharedPtr<FJsonObject> O = BenchObj(N, true);
					if (L.Num() == All.Num()) O->RemoveField(TEXT("only")); else BenchUi::SetStrings(O, TEXT("only"), L);
					Edited();
				})
		];
	}
	const BenchUi::FSpecField& F = BenchUi::SpecField(TEXT("benchmarks.") + N + TEXT(".only"));
	return BenchUi::Row(F.Label, F.Help, W);
}

TSharedRef<SWidget> SFSDSBenchPage::MakeCountRow(const FBench& B, const FString& Setting, const FString& Label, const FString& Help)
{
	const FString N = B.Name;
	auto Holder = [this, N, Setting](bool bCreate) { return Setting.IsEmpty() ? BenchObj(N, bCreate) : SettingsObj(N, bCreate); };
	const FString Key = Setting.IsEmpty() ? FString(TEXT("repeats")) : Setting;
	return BenchUi::Row(Label, Help,
		SNew(SBox).HAlign(HAlign_Left)
		[
			SNew(SSpinBox<int32>)
			.MinValue(1).MaxValue(100).MinSliderValue(1).MaxSliderValue(20)
			.MinDesiredWidth(90.f)
			.Value_Lambda([Holder, Key]()
			{
				const TSharedPtr<FJsonObject> O = Holder(false);
				double R = 1.0;
				if (O.IsValid()) O->TryGetNumberField(Key, R);
				return FMath::Max(1, (int32)R);
			})
			.OnValueChanged_Lambda([this, Holder, Key](int32 V)
			{
				const TSharedPtr<FJsonObject> O = Holder(true);
				double Was = 1.0;
				O->TryGetNumberField(Key, Was);
				if ((int32)Was == V) return;
				if (V <= 1) O->RemoveField(Key); else O->SetNumberField(Key, V);
				Edited();
			})
			.Font(BenchUi::Font(10))
		]);
}

TSharedRef<SWidget> SFSDSBenchPage::MakePipelineChoice()
{
	const BenchUi::FSpecField& On = BenchUi::SpecField(FString::Printf(TEXT("benchmarks.*.settings.%s"), BenchUi::PipelineOnSetting));
	const FText Tip = FText::FromString(On.Label + TEXT(". ") + On.Help);
	auto Where = [this, Tip](const FString& Choice, const FString& Part, const FText& Label)
	{
		return BenchUi::Choice(
			TAttribute<FText>::CreateLambda([this, Part, Label]()
			{
				switch (BoxState(Part))
				{
				case EBox::NotNow: return FText::Format(LOCTEXT("NotNowSuffix", "{0} (not now)"), Label);
				case EBox::Never: return FText::Format(LOCTEXT("NeverSuffix", "{0} (not here)"), Label);
				default: return Label;
				}
			}),
			[this, Choice]() { return PipelineOn() == Choice; },
			[this, Choice]() { SetPipelineOn(Choice); },
			Tip,
			TAttribute<bool>::CreateLambda([this, Part, Choice]() { return PipelineOn() == Choice || BoxState(Part) != EBox::Never; }));
	};
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0) [ Where(BenchUi::OnThisPc, TEXT("pipeline_bench_pc"), FText::FromString(On.Option(BenchUi::OnThisPc))) ]
		+ SHorizontalBox::Slot().AutoWidth() [ Where(BenchUi::OnPanda, TEXT("latte_panda"), FText::FromString(On.Option(BenchUi::OnPanda))) ];
}

TSharedRef<SWidget> SFSDSBenchPage::MakeComponents()
{
	auto VersionOf = [this](const TCHAR* Repo, const TCHAR* Prefix)
	{
		return [this, Repo = FString(Repo), Prefix = FString(Prefix)]()
		{
			const FCode* C = Code.Find(Repo);
			if (!C) return FPlatformTime::Seconds() < MachineCheckUntil ? FString(TEXT("Checking...")) : FString(TEXT("Version not known yet"));
			FString S = C->Branch.IsEmpty()
				? FString::Printf(TEXT("%s @ %s, the commit IFSSIM pins"), *Prefix, *C->Commit)
				: FString::Printf(TEXT("%s %s @ %s"), *Prefix, *C->Branch, *C->Commit);
			if (C->bDirty) S += TEXT(", with local changes");
			return S;
		};
	};
	TSharedRef<SWrapBox> Boxes = SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(8.f, 8.f));

	// The sim: this one on Local; on a runner, a branch, PR, commit or snapshot it checks out.
	const BenchUi::FSpecField& SimCode = BenchUi::SpecField(TEXT("code.ifssim"));
	auto SimVersion = [this, Own = VersionOf(TEXT("ifssim"), TEXT("IFSSIM"))]()
	{
		const FString Ref = CodeRef(TEXT("ifssim"));
		if (Ref.IsEmpty() && bRunner) return FString(TEXT("IFSSIM: your working copy, snapshotted when you queue (uncommitted files too)"));
		if (Ref.IsEmpty()) return Own();
		return bRunner ? FString::Printf(TEXT("IFSSIM %s, checked out on the runner"), *Ref)
			: FString::Printf(TEXT("%s (IFSSIM %s is for a runner: a local run uses this sim)"), *Own(), *Ref);
	};
	TSharedRef<SWidget> SimExtra = SNew(SBox)
		.Visibility_Lambda([this]() { return bRunner ? EVisibility::Visible : EVisibility::Collapsed; })
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
			[
				BenchUi::Button(LOCTEXT("ChangeSimVersion", "Change version"), BenchUi::PlainBtn, [this, Title = SimCode.Label]()
				{
					OpenPicker(Title, IfssimRepo, CodeRef(TEXT("ifssim")), [this](const FString& Ref) { SetCodeRef(TEXT("ifssim"), Ref); });
				}, TAttribute<bool>::CreateLambda([this]() { return !IfssimRepo.IsEmpty(); }))
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox).Visibility_Lambda([this]() { return CodeRef(TEXT("ifssim")).IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
				[
					BenchUi::Button(LOCTEXT("UseRunnerSim", "Use my working copy"), BenchUi::PlainBtn, [this]() { SetCodeRef(TEXT("ifssim"), FString()); })
				]
			]
		];
	Boxes->AddSlot()
	[
		MakeComponent(LOCTEXT("CompSim", "Sim"), []() { return FString(TEXT("sim")); }, SimVersion, SimExtra,
			FText::FromString(SimCode.Help))
	];

	// The pipeline: where it runs, and which commit.
	TSharedRef<SVerticalBox> PipeExtra = SNew(SVerticalBox);
	if (CanPickPipeline()) PipeExtra->AddSlot().AutoHeight() [ MakePipelineChoice() ];
	PipeExtra->AddSlot().AutoHeight().Padding(0, 8, 0, 0)
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
		[
			BenchUi::Button(LOCTEXT("ChangeVersion", "Change version"), BenchUi::PlainBtn, [this]()
			{
				OpenPicker(BenchUi::SpecField(TEXT("code.pipeline")).Label, PipelineRepo, CodeRef(TEXT("pipeline")), [this](const FString& Ref) { SetCodeRef(TEXT("pipeline"), Ref); });
			}, TAttribute<bool>::CreateLambda([this]() { return !PipelineRepo.IsEmpty(); }))
		]
		+ SHorizontalBox::Slot().AutoWidth()
		[
			SNew(SBox).Visibility_Lambda([this]() { return CodeRef(TEXT("pipeline")).IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
			[
				BenchUi::Button(LOCTEXT("UseCheckout", "Use this checkout's"), BenchUi::PlainBtn, [this]() { SetCodeRef(TEXT("pipeline"), FString()); })
			]
		]
	];
	auto PipeVersion = [this, Own = VersionOf(TEXT("pipeline"), TEXT("IFS09"))]()
	{
		const FString Ref = CodeRef(TEXT("pipeline"));
		if (Ref.IsEmpty() && bRunner) return FString(TEXT("IFS09: your working copy's pipeline/, snapshotted when you queue"));
		return Ref.IsEmpty() ? Own() : FString::Printf(TEXT("IFS09 %s, fetched when the run starts (not this checkout's pipeline/)"), *Ref);
	};
	Boxes->AddSlot()
	[
		MakeComponent(LOCTEXT("CompPipeline", "Pipeline"),
			[this]() { return PipelineOn() == BenchUi::OnPanda ? FString(TEXT("latte_panda")) : FString(TEXT("pipeline_bench_pc")); },
			PipeVersion, PipeExtra, FText::GetEmpty())
	];

	// The boards: none, real or emulated.
	auto BoardsVersion = [this]()
	{
		const FString Mode = BoardsMode();
		if (Mode.IsEmpty()) return FString(TEXT("Not in this run."));
		TArray<FString> Bits;
		const TSharedPtr<FJsonObject> B = BoardsObj();
		const TSharedPtr<FJsonObject>* Fw = nullptr;
		for (const FString& Board : BoardsInRun())
		{
			FString Ref;
			if (B.IsValid() && B->TryGetObjectField(TEXT("firmware"), Fw)) (*Fw)->TryGetStringField(Board, Ref);
			const FFirmware* F = Firmware.Find(Board);
			Bits.Add(FString::Printf(TEXT("%s %s"), *Board.ToUpper(), Ref.IsEmpty() ? (F ? *F->Default : TEXT("?")) : *Ref));
		}
		return FString::Printf(TEXT("%s: %s"), Mode == TEXT("hil") ? TEXT("Real boards (bench-01)") : TEXT("Emulated (vHIL)"),
			*FString::Join(Bits, TEXT(", ")));
	};
	Boxes->AddSlot()
	[
		MakeComponent(LOCTEXT("CompBoards", "ECU, AMS, uDV"), [this]() { return BoardsMode(); }, BoardsVersion, MakeBoardsChoices(),
			FText::GetEmpty(), 420.f)
	];

	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center) [ BenchUi::Heading(LOCTEXT("Components", "COMPONENTS")) ]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(10, 0, 0, 0)
			[
				BenchUi::Small(TAttribute<FText>::CreateLambda([this]()
				{
					if (bRunner)
					{
						const FRunner* R = CurrentRunner();
						if (!R) return LOCTEXT("RunnerGone", "That runner isn't listed any more.");
						if (!R->Reason.IsEmpty() && (!R->bKnown || R->bStale)) return FText::Format(LOCTEXT("RunnerUnknownWhy", "Not known: {0}."), FText::FromString(R->Reason));
						return FText::Format(LOCTEXT("RunnerKnown", "{0}, checked {1} s ago. Outlined: what this run needs."),
							FText::FromString(R->Name), FText::AsNumber(FMath::RoundToInt(R->AgeS)));
					}
					if (FPlatformTime::Seconds() < MachineCheckUntil && (!bRigKnown || bRigStale)) return LOCTEXT("CheckingMachine", "Checking this machine...");
					if (!bRigKnown || bRigStale) return FText::Format(LOCTEXT("RigUnknown", "Not known: {0}."), FText::FromString(RigReason));
					return FText::Format(LOCTEXT("RigKnown", "This machine ({0}), checked {1} s ago. Outlined: what this run needs."),
						FText::FromString(RigId), FText::AsNumber(FMath::RoundToInt(RigAge)));
				}))
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				BenchUi::Button(LOCTEXT("CheckAgain", "Check again"), BenchUi::PlainBtn, [this]() { CheckMachine(); },
					TAttribute<bool>::CreateLambda([this]() { return FPlatformTime::Seconds() >= MachineCheckUntil && !RepoDir().IsEmpty(); }))
			]
		]
		+ SVerticalBox::Slot().AutoHeight() [ Boxes ];
}

TSharedRef<SWidget> SFSDSBenchPage::MakeComponent(const FText& Title, TFunction<FString()> Part, TFunction<FString()> Version,
	TSharedPtr<SWidget> Extra, const FText& BoxNote, float Width)
{
	auto Color = [this, Part]()
	{
		switch (BoxState(Part()))
		{
		case EBox::Ready: return BenchUi::Good;
		case EBox::NotNow: return BenchUi::Yellow;
		default: return BenchUi::Grey;
		}
	};
	auto Needed = [this, Part]() { return Needs().Contains(Part()); };
	TSharedRef<SVerticalBox> Body = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(STextBlock).Text(Title).Font(BenchUi::Font(12, TEXT("Bold"))).ColorAndOpacity(FLinearColor::White)
		]
		// the state: a coloured dot, the words in white
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top).Padding(0, 3, 6, 0)
			[
				SNew(SBox).WidthOverride(10.f).HeightOverride(10.f)
				[
					SNew(SBorder).BorderImage(BenchUi::White()).BorderBackgroundColor_Lambda([Color]() { return FSlateColor(Color()); })
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(STextBlock)
				.Text_Lambda([this, Part]()
				{
					FString Why;
					if (Part().IsEmpty()) return LOCTEXT("NotInRun", "Not in this run");
					const EBox State = BoxState(Part(), &Why);
					const TCHAR* Word = State == EBox::Ready ? TEXT("Ready") : State == EBox::NotNow ? TEXT("Not now")
						: State == EBox::Never ? TEXT("Not on this machine") : TEXT("Not known");
					return FText::FromString(Why.IsEmpty() ? FString(Word) : FString::Printf(TEXT("%s: %s"), Word, *Why));
				})
				.ColorAndOpacity(BenchUi::Ink)
				.Font(BenchUi::Font(10, TEXT("Bold"))).AutoWrapText(true)
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 8, 0, 0)
		[
			SNew(STextBlock).Text_Lambda([Version]() { return FText::FromString(Version()); })
			.Font(BenchUi::Font(10)).ColorAndOpacity(BenchUi::Ink).AutoWrapText(true)
		];
	if (Extra.IsValid())
	{
		Body->AddSlot().AutoHeight().Padding(0, 8, 0, 0) [ Extra.ToSharedRef() ];
	}
	if (!BoxNote.IsEmpty())
	{
		Body->AddSlot().AutoHeight().Padding(0, 8, 0, 0)
		[
			SNew(STextBlock).Text(BoxNote).Font(BenchUi::Font(9)).ColorAndOpacity(BenchUi::Muted).AutoWrapText(true)
		];
	}
	// A coloured edge marks what the run needs.
	return SNew(SBorder)
		.BorderImage(BenchUi::White())
		.BorderBackgroundColor_Lambda([Color, Needed]() { return FSlateColor(Needed() ? Color() : BenchUi::Edge); })
		.Padding(2.f)
		[
			SNew(SBox).WidthOverride(Width).MinDesiredHeight(150.f)
			[
				SNew(SBorder)
				.BorderImage(BenchUi::White())
				.BorderBackgroundColor(BenchUi::Field)
				.Padding(FMargin(12.f, 10.f))
				[
					Body
				]
			]
		];
}

TSharedRef<SWidget> SFSDSBenchPage::MakeOverridesRow()
{
	auto Open = BenchUi::Button(LOCTEXT("OpenOverrides", "Open the folder"), BenchUi::PlainBtn, []()
	{
		const FString Repo = RepoDir();
		if (Repo.IsEmpty()) return;
		const FString Dir = FPaths::Combine(Repo, TEXT("tools/sim_benchmark/specs/overrides"));
		IFileManager::Get().MakeDirectory(*Dir, true);
		FPlatformProcess::ExploreFolder(*Dir);
	}, TAttribute<bool>::CreateLambda([]() { return !RepoDir().IsEmpty(); }));

	TSharedRef<SWrapBox> W = BenchUi::Wrap();
	W->AddSlot()
	[
		BenchUi::Choice(LOCTEXT("NoOverride", "None"), [this]() { return ChosenOverrides.Num() == 0; },
			[this]() { ChosenOverrides.Reset(); Edited(); })
	];
	for (const FOverride& O : Overrides)
	{
		if (!O.Error.IsEmpty())
		{
			W->AddSlot() [ BenchUi::Small(FText::FromString(O.Error), BenchUi::Bad) ];
			continue;
		}
		W->AddSlot()
		[
			BenchUi::Choice(FText::FromString(O.Name), [this, N = O.Name]() { return ChosenOverrides.Contains(N); },
				[this, N = O.Name]() { if (ChosenOverrides.Remove(N) == 0) ChosenOverrides.Add(N); Edited(); },
				FText::FromString(O.About))
		];
	}
	W->AddSlot() [ Open ];
	const BenchUi::FSpecField& F = BenchUi::SpecField(TEXT("pipeline"));
	return BenchUi::Row(F.Label,
		Overrides.Num() == 0 ? TEXT("Files of pipeline parameter changes (YAML, a pipeline: section) go in the overrides folder; Refresh shows them.")
			: F.Help,
		W);
}

TSharedRef<SWidget> SFSDSBenchPage::MakeSettingRow(const FBench& B, const FSetting& S)
{
	FString Label, Help;
	BenchUi::Words(B.Name, S.Name, S.Help, Label, Help);
	const FString N = B.Name, Key = S.Name;

	// Yes or no.
	if (S.Type == TEXT("boolean"))
	{
		// Unset is off, except that a runner's agent stops a running stack unless told not to.
		auto Is = [this, N, Key](bool bWant)
		{
			const TSharedPtr<FJsonObject> O = SettingsObj(N);
			bool V = false;
			if (!O.IsValid() || !O->TryGetBoolField(Key, V)) V = bRunner && Key == TEXT("replace_stack");
			return V == bWant;
		};
		auto Set = [this, N, Key](bool bTo) { SettingsObj(N, true)->SetBoolField(Key, bTo); Edited(); };
		return BenchUi::Row(Label, Help,
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
			[
				BenchUi::Choice(LOCTEXT("On", "Yes"), [Is]() { return Is(true); }, [Set]() { Set(true); })
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				BenchUi::Choice(LOCTEXT("Off", "No"), [Is]() { return Is(false); }, [Set]() { Set(false); })
			]);
	}

	// One of a few values: the manifest's choices, or the registry's (the stack's).
	TArray<TPair<FString, FText>> Choices;
	for (const FString& C : S.Choices) Choices.Emplace(C, FText::FromString(C));
	if (Choices.Num() == 0)
	{
		for (const TPair<FString, FString>& O : BenchUi::SpecField(TEXT("benchmarks.") + N + TEXT(".settings.") + Key).Options)
		{
			Choices.Emplace(O.Key, FText::FromString(O.Value));
		}
	}
	if (Choices.Num() > 0)
	{
		TSharedRef<SWrapBox> W = BenchUi::Wrap();
		for (const TPair<FString, FText>& C : Choices)
		{
			W->AddSlot()
			[
				BenchUi::Choice(C.Value, [this, N, Key, V = C.Key]()
					{
						const FString Now = BenchUi::FieldValue(SettingsObj(N), Key);
						return (Now.IsEmpty() ? BenchUi::Unset(Key) : Now) == V;
					},
					[this, N, Key, V = C.Key, Type = S.Type]() { BenchUi::SetTyped(SettingsObj(N, true), Key, V, Type); Edited(); })
			];
		}
		return BenchUi::Row(Label, Help, W);
	}

	// Typed: a number or text; empty shows what the benchmark then uses.
	const FString FieldKey = N + TEXT(".") + Key;
	FieldText.Add(FieldKey, BenchUi::FieldValue(SettingsObj(N), Key));
	return BenchUi::Row(Label, Help,
		SNew(SBox).HAlign(HAlign_Left)
		[
			SNew(SEditableTextBox)
			.HintText(FText::FromString(BenchUi::Unset(Key)))
			.MinDesiredWidth(S.Type == TEXT("string") ? 320.f : 110.f)
			.Text_Lambda([this, FieldKey]() { const FString* T = FieldText.Find(FieldKey); return FText::FromString(T ? *T : FString()); })
			.OnTextChanged_Lambda([this, N, Key, FieldKey, Type = S.Type](const FText& T)
			{
				FieldText.Add(FieldKey, T.ToString());
				BenchUi::SetTyped(SettingsObj(N, true), Key, T.ToString(), Type);
				Edited();
			})
			.Font(BenchUi::Font(10))
		]);
}

FString SFSDSBenchPage::CodeRef(const FString& Repo) const
{
	const TSharedPtr<FJsonObject>* CodeObj = nullptr;
	FString Ref;
	if (Draft->TryGetObjectField(TEXT("code"), CodeObj)) (*CodeObj)->TryGetStringField(Repo, Ref);
	return Ref;
}

void SFSDSBenchPage::SetCodeRef(const FString& Repo, const FString& Ref)
{
	const TSharedPtr<FJsonObject>* Have = nullptr;
	const TSharedPtr<FJsonObject> CodeObj = Draft->TryGetObjectField(TEXT("code"), Have) ? *Have : MakeShared<FJsonObject>();
	if (Ref.TrimStartAndEnd().IsEmpty()) CodeObj->RemoveField(Repo); else CodeObj->SetStringField(Repo, Ref.TrimStartAndEnd());
	if (CodeObj->Values.Num() == 0) Draft->RemoveField(TEXT("code")); else Draft->SetObjectField(TEXT("code"), CodeObj);
	Edited();
	RebuildSetup();
}

TSharedPtr<FJsonObject> SFSDSBenchPage::BoardsObj(bool bCreate) const
{
	const TSharedPtr<FJsonObject>* B = nullptr;
	if (Draft->TryGetObjectField(TEXT("boards"), B)) return *B;
	if (!bCreate) return nullptr;
	const TSharedPtr<FJsonObject> New = MakeShared<FJsonObject>();
	Draft->SetObjectField(TEXT("boards"), New);
	return New;
}

FString SFSDSBenchPage::BoardsMode() const
{
	const TSharedPtr<FJsonObject> B = BoardsObj();
	FString Mode;
	if (B.IsValid()) B->TryGetStringField(TEXT("mode"), Mode);
	return Mode;
}

void SFSDSBenchPage::SetBoardsMode(const FString& Mode)
{
	if (Mode.IsEmpty())
	{
		Draft->RemoveField(TEXT("boards"));
	}
	else
	{
		const TSharedPtr<FJsonObject> B = BoardsObj(true);
		B->SetStringField(TEXT("mode"), Mode);
		if (Mode == TEXT("vhil") && !B->HasField(TEXT("system")) && VhilSystems.Num() > 0)
		{
			B->SetStringField(TEXT("system"), VhilSystems.Last().Key);   // all the boards: the fullest system
		}
		if (Mode == TEXT("hil")) B->RemoveField(TEXT("system"));
		// firmware for boards no longer in the run would be refused
		const TSharedPtr<FJsonObject>* Fw = nullptr;
		if (B->TryGetObjectField(TEXT("firmware"), Fw))
		{
			const TArray<FString> In = BoardsInRun();
			TArray<FString> Drop;
			for (const auto& KV : (*Fw)->Values) if (!In.Contains(FString(*KV.Key))) Drop.Add(FString(*KV.Key));
			for (const FString& D : Drop) (*Fw)->RemoveField(D);
		}
	}
	Edited();
	RebuildSetup();
}

TArray<FString> SFSDSBenchPage::BoardsInRun() const
{
	const FString Mode = BoardsMode();
	if (Mode == TEXT("hil")) return HilBoards;
	if (Mode != TEXT("vhil")) return {};
	const TSharedPtr<FJsonObject> B = BoardsObj();
	FString System;
	if (B.IsValid()) B->TryGetStringField(TEXT("system"), System);
	for (const auto& Sys : VhilSystems) if (Sys.Key == System) return Sys.Value;
	return {};
}

TSharedRef<SWidget> SFSDSBenchPage::MakeBoardsChoices()
{
	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	const BenchUi::FSpecField& ModeField = BenchUi::SpecField(TEXT("boards.mode"));
	// Like the pipeline's LattePanda: a mode this machine can't have isn't selectable
	// (the rig check's hil and vhil parts), unless the spec already has it.
	auto Mode = [this](const FString& M, const FText& Label)
	{
		return BenchUi::Choice(
			TAttribute<FText>::CreateLambda([this, M, Label]()
			{
				if (M.IsEmpty()) return Label;
				switch (BoxState(M))
				{
				case EBox::NotNow: return FText::Format(LOCTEXT("ModeNotNow", "{0} (not now)"), Label);
				case EBox::Never: return FText::Format(LOCTEXT("ModeNever", "{0} (not here)"), Label);
				default: return Label;
				}
			}),
			[this, M]() { return BoardsMode() == M; }, [this, M]() { SetBoardsMode(M); },
			M == TEXT("hil") ? LOCTEXT("HilTip", "The real boards on IFS_HIL's bench-01.")
				: M == TEXT("vhil") ? LOCTEXT("VhilTip", "Emulated boards (IFS-vHIL), in Docker on this machine.") : FText::GetEmpty(),
			TAttribute<bool>::CreateLambda([this, M]() { return M.IsEmpty() || BoardsMode() == M || BoxState(M) != EBox::Never; }));
	};
	V->AddSlot().AutoHeight()
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0) [ Mode(FString(), LOCTEXT("BoardsNone", "None")) ]
		+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0) [ Mode(TEXT("hil"), FText::FromString(ModeField.Option(TEXT("hil")))) ]
		+ SHorizontalBox::Slot().AutoWidth() [ Mode(TEXT("vhil"), FText::FromString(ModeField.Option(TEXT("vhil")))) ]
	];
	// Why a mode can't be picked, as the check says (the same reason for both today).
	V->AddSlot().AutoHeight().Padding(0, 4, 0, 0)
	[
		BenchUi::Small(TAttribute<FText>::CreateLambda([this]()
		{
			TArray<FString> Out;
			for (const TCHAR* M : { TEXT("hil"), TEXT("vhil") })
			{
				FString Why;
				if (BoxState(M, &Why) == EBox::Never && !Why.IsEmpty())
				{
					Out.AddUnique(FString::Printf(TEXT("%s"), *Why));
				}
			}
			return Out.Num() ? FText::FromString(TEXT("Not on this machine: ") + FString::Join(Out, TEXT("; ")) + TEXT("."))
				: FText::GetEmpty();
		}))
	];
	if (BoardsMode() == TEXT("vhil"))
	{
		TSharedRef<SWrapBox> Systems = BenchUi::Wrap();
		for (const auto& Sys : VhilSystems)
		{
			Systems->AddSlot()
			[
				BenchUi::Choice(FText::FromString(Sys.Key),
					[this, Id = Sys.Key]() { FString S; const auto B = BoardsObj(); return B.IsValid() && B->TryGetStringField(TEXT("system"), S) && S == Id; },
					[this, Id = Sys.Key]() { BoardsObj(true)->SetStringField(TEXT("system"), Id); SetBoardsMode(TEXT("vhil")); },
					FText::FromString(FString::Printf(TEXT("IFS-vHIL systems/%s.yaml"), *Sys.Key)))
			];
		}
		V->AddSlot().AutoHeight().Padding(0, 8, 0, 2) [ BenchUi::Small(FText::FromString(BenchUi::SpecField(TEXT("boards.system")).Label)) ];
		V->AddSlot().AutoHeight() [ Systems ];
	}
	for (const FString& Board : BoardsInRun())
	{
		const FFirmware* F = Firmware.Find(Board);
		const FString Repo = F ? F->Repo : FString();
		const FString Key = TEXT("fw.") + Board;
		FString Ref;
		const TSharedPtr<FJsonObject> B = BoardsObj();
		const TSharedPtr<FJsonObject>* Fw = nullptr;
		if (B.IsValid() && B->TryGetObjectField(TEXT("firmware"), Fw)) (*Fw)->TryGetStringField(Board, Ref);
		SetupText.Add(Key, Ref);
		auto Set = [this, Board, Key](const FString& R)
		{
			const TSharedPtr<FJsonObject> Obj = BoardsObj(true);
			const TSharedPtr<FJsonObject>* Have = nullptr;
			const TSharedPtr<FJsonObject> FwObj = Obj->TryGetObjectField(TEXT("firmware"), Have) ? *Have : MakeShared<FJsonObject>();
			if (R.TrimStartAndEnd().IsEmpty()) FwObj->RemoveField(Board); else FwObj->SetStringField(Board, R.TrimStartAndEnd());
			Obj->SetObjectField(TEXT("firmware"), FwObj);
			SetupText.Add(Key, R);
			Edited();
		};
		V->AddSlot().AutoHeight().Padding(0, 8, 0, 0)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 8, 0)
			[
				SNew(SBox).WidthOverride(46.f)
				[
					SNew(STextBlock).Text(FText::FromString(Board.ToUpper())).Font(BenchUi::Font(10, TEXT("Bold"))).ColorAndOpacity(BenchUi::Ink)
					.ToolTipText(FText::FromString(Repo))
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0, 0, 6, 0)
			[
				SNew(SEditableTextBox)
				.HintText(FText::FromString(F && !F->Default.IsEmpty() ? F->Default : TEXT("branch, #PR or commit")))
				.ToolTipText(FText::FromString(BenchUi::SpecField(TEXT("boards.firmware.") + Board).Help))
				.Text_Lambda([this, Key]() { const FString* T = SetupText.Find(Key); return FText::FromString(T ? *T : FString()); })
				.OnTextChanged_Lambda([Set](const FText& T) { Set(T.ToString()); })
				.Font(BenchUi::Font(10))
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				BenchUi::Button(LOCTEXT("PickRef", "Pick"), BenchUi::PlainBtn, [this, Board, Repo, Set, Key]()
				{
					const FString* Now = SetupText.Find(Key);
					OpenPicker(FString::Printf(TEXT("%s firmware (%s)"), *Board.ToUpper(), *Repo), Repo, Now ? *Now : FString(),
						[this, Set](const FString& R) { Set(R); RebuildSetup(); });
				}, !Repo.IsEmpty())
			]
		];
	}
	return V;
}

void SFSDSBenchPage::OpenPicker(const FString& Title, const FString& Repo, const FString& Current, TFunction<void(const FString&)> OnPick)
{
	PickerTitle = Title;
	PickerRepo = Repo;
	PickerSet = MoveTemp(OnPick);
	PickerBranches.Reset();
	PickerPulls.Reset();
	PickerError.Reset();
	PickerDefault.Reset();
	PickerCommits.Reset();
	CommitsFor.Reset();
	CommitsError.Reset();
	// "branch@commit": the two fields; a bare commit goes in the commit field
	PickerBranch = Current;
	PickerCommit.Reset();
	FString Base, Pinned;
	if (Current.Split(TEXT("@"), &Base, &Pinned, ESearchCase::CaseSensitive, ESearchDir::FromEnd)) { PickerBranch = Base; PickerCommit = Pinned; }
	FetchRefs(Repo);
	FetchCommits();
	RebuildSetup();
}

void SFSDSBenchPage::FetchRefs(const FString& Repo)
{
	if (!Client.IsValid() || Repo.IsEmpty()) return;
	bPickerLoading = true;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Get(FString::Printf(TEXT("/api/bench/refs?repo=%s"), *FGenericPlatformHttp::UrlEncode(Repo)), [Weak, Repo](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid() || Self->PickerRepo != Repo) return;
		// no rebuild: the fields ask for their suggestions as you type, and a rebuild would take their focus
		Self->bPickerLoading = false;
		const TSharedPtr<FJsonObject> O = R.Object();
		if (!R.Ok() || !O.IsValid())
		{
			Self->PickerError = Self->Unreachable(TEXT("Couldn't list the branches"), R) + TEXT(" Type a branch, #PR or commit.");
			return;
		}
		O->TryGetStringField(TEXT("error"), Self->PickerError);
		O->TryGetStringField(TEXT("default"), Self->PickerDefault);
		O->TryGetStringArrayField(TEXT("branches"), Self->PickerBranches);
		const TArray<TSharedPtr<FJsonValue>>* Pulls = nullptr;
		if (O->TryGetArrayField(TEXT("pulls"), Pulls))
		{
			for (const auto& V : *Pulls)
			{
				const TSharedPtr<FJsonObject>* PO = nullptr;
				if (!V.IsValid() || !V->TryGetObject(PO)) continue;
				FPull P;
				(*PO)->TryGetNumberField(TEXT("number"), P.Number);
				(*PO)->TryGetStringField(TEXT("title"), P.Title);
				(*PO)->TryGetStringField(TEXT("branch"), P.Branch);
				Self->PickerPulls.Add(P);
			}
		}
		if (Self->PickerBranch.IsEmpty() && !Self->PickerDefault.IsEmpty() && Self->CommitsFor.IsEmpty())
		{
			// nothing chosen yet: offer the default branch's commits
			Self->FetchCommits();
		}
	}, 12.f);
}

void SFSDSBenchPage::FetchCommits()
{
	const FString Branch = PickerBranch.TrimStartAndEnd().IsEmpty() ? PickerDefault : PickerBranch.TrimStartAndEnd();
	if (!Client.IsValid() || PickerRepo.IsEmpty() || Branch.IsEmpty() || Branch == CommitsFor) return;
	CommitsFor = Branch;
	PickerCommits.Reset();
	CommitsError.Reset();
	bCommitsLoading = true;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	const FString Repo = PickerRepo;
	Client->Get(FString::Printf(TEXT("/api/bench/refs?repo=%s&branch=%s"), *FGenericPlatformHttp::UrlEncode(Repo),
		*FGenericPlatformHttp::UrlEncode(Branch)), [Weak, Repo, Branch](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid() || Self->PickerRepo != Repo || Self->CommitsFor != Branch) return;
		Self->bCommitsLoading = false;
		const TSharedPtr<FJsonObject> O = R.Object();
		if (!R.Ok() || !O.IsValid()) { Self->CommitsError = Self->Unreachable(TEXT("Couldn't list its commits"), R); return; }
		O->TryGetStringField(TEXT("error"), Self->CommitsError);
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (O->TryGetArrayField(TEXT("commits"), List))
		{
			for (const auto& V : *List)
			{
				const TSharedPtr<FJsonObject>* CO = nullptr;
				if (!V.IsValid() || !V->TryGetObject(CO)) continue;
				FCommit C;
				(*CO)->TryGetStringField(TEXT("sha"), C.Sha);
				(*CO)->TryGetStringField(TEXT("date"), C.Date);
				(*CO)->TryGetStringField(TEXT("message"), C.Message);
				Self->PickerCommits.Add(C);
			}
		}
	}, 12.f);
}

TSharedRef<SWidget> SFSDSBenchPage::MakePicker()
{
	// "#88 Loop closure (feat/a)" -> "#88"; "abc1234  2026-11-12  message" -> "abc1234"
	auto FirstWord = [](const FString& S)
	{
		FString T = S.TrimStartAndEnd();
		int32 Space = INDEX_NONE;
		return T.FindChar(TEXT(' '), Space) ? T.Left(Space) : T;
	};
	auto Chosen = [this]()
	{
		const FString B = PickerBranch.TrimStartAndEnd(), C = PickerCommit.TrimStartAndEnd();
		return B.IsEmpty() ? C : C.IsEmpty() ? B : B + TEXT("@") + C;
	};
	auto Row = [](const FText& Label, TSharedRef<SWidget> Field, TAttribute<FText> Help)
	{
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top).Padding(0, 4, 10, 0)
			[
				SNew(SBox).WidthOverride(110.f) [ SNew(STextBlock).Text(Label).Font(BenchUi::Font(10, TEXT("Bold"))).ColorAndOpacity(BenchUi::Ink) ]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left) [ Field ]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 3, 0, 0) [ BenchUi::Small(Help) ]
			];
	};

	TSharedRef<SWidget> BranchField = SNew(SSuggestionTextBox)
		.MinDesiredWidth(380.f)
		.ForegroundColor(FLinearColor::White)   // its default style draws dark text
		.Font(BenchUi::Font(10))
		.HintText_Lambda([this]() { return FText::FromString(PickerDefault.IsEmpty() ? FString(TEXT("a branch or #PR")) : PickerDefault); })
		.Text_Lambda([this]() { return FText::FromString(PickerBranch); })
		.CommitOnSuggestionSelected(true)
		.SuggestionListMaxHeight(260.f)
		.OnShowingSuggestions_Lambda([this](const FString& Typed, TArray<FString>& Out)
		{
			const FString T = Typed.TrimStartAndEnd().ToLower();
			for (const FPull& P : PickerPulls)
			{
				const FString S = FString::Printf(TEXT("#%d %s (%s)"), P.Number, *P.Title, *P.Branch);
				if (T.IsEmpty() || S.ToLower().Contains(T)) Out.Add(S);
			}
			for (const FString& B : PickerBranches)
			{
				if (T.IsEmpty() || B.ToLower().Contains(T)) Out.Add(B);
			}
			if (Out.Num() > 25) Out.SetNum(25);
		})
		.OnTextChanged_Lambda([this](const FText& T) { PickerBranch = T.ToString(); })
		.OnTextCommitted_Lambda([this, FirstWord](const FText& T, ETextCommit::Type)
		{
			PickerBranch = T.ToString().StartsWith(TEXT("#")) ? FirstWord(T.ToString()) : T.ToString().TrimStartAndEnd();
			if (PickerBranch.IsEmpty() || !PickerCommits.ContainsByPredicate([this](const FCommit& C) { return C.Sha == PickerCommit; }))
			{
				PickerCommit.Reset();   // a commit of the old branch
			}
			FetchCommits();
		});

	TSharedRef<SWidget> CommitField = SNew(SSuggestionTextBox)
		.MinDesiredWidth(380.f)
		.ForegroundColor(FLinearColor::White)   // its default style draws dark text
		.Font(BenchUi::Font(10))
		.HintText(LOCTEXT("CommitHint", "its latest when the run starts"))
		.Text_Lambda([this]() { return FText::FromString(PickerCommit); })
		.CommitOnSuggestionSelected(true)
		.SuggestionListMaxHeight(260.f)
		.OnShowingSuggestions_Lambda([this](const FString& Typed, TArray<FString>& Out)
		{
			FetchCommits();   // the branch may have been typed without Enter
			const FString T = Typed.TrimStartAndEnd().ToLower();
			for (const FCommit& C : PickerCommits)
			{
				const FString S = FString::Printf(TEXT("%s  %s  %s"), *C.Sha, *C.Date, *C.Message);
				if (T.IsEmpty() || S.ToLower().Contains(T)) Out.Add(S);
			}
		})
		.OnTextChanged_Lambda([this](const FText& T) { PickerCommit = T.ToString(); })
		.OnTextCommitted_Lambda([this, FirstWord](const FText& T, ETextCommit::Type) { PickerCommit = FirstWord(T.ToString()); });

	return SNew(SBorder)
		.BorderImage(BenchUi::White())
		.BorderBackgroundColor(BenchUi::Card)
		.Padding(FMargin(14.f, 10.f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
				[
					SNew(STextBlock).Text(FText::FromString(FString::Printf(TEXT("Version of %s"), *PickerTitle)))
					.Font(BenchUi::Font(12, TEXT("Bold"))).ColorAndOpacity(FLinearColor::White)
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					BenchUi::Button(LOCTEXT("ClosePicker", "Close"), BenchUi::PlainBtn, [this]() { PickerRepo.Reset(); RebuildSetup(); })
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 10, 0, 0)
			[
				Row(LOCTEXT("BranchLabel", "Branch or PR"), BranchField, TAttribute<FText>::CreateLambda([this]()
				{
					if (bPickerLoading) return LOCTEXT("AskingGitHub", "Asking GitHub...");
					if (!PickerError.IsEmpty()) return FText::FromString(PickerError);
					return FText::Format(LOCTEXT("BranchHelp", "Type to see the matching ones: {0} open {0}|plural(one=PR,other=PRs), {1} branches. Empty: {2}."),
						FText::AsNumber(PickerPulls.Num()), FText::AsNumber(PickerBranches.Num()),
						FText::FromString(PickerDefault));
				}))
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 10, 0, 0)
			[
				Row(LOCTEXT("CommitLabel", "Commit"), CommitField, TAttribute<FText>::CreateLambda([this]()
				{
					if (bCommitsLoading) return LOCTEXT("AskingCommits", "Asking GitHub for its commits...");
					if (!CommitsError.IsEmpty()) return FText::FromString(CommitsError);
					if (PickerCommits.Num() == 0) return LOCTEXT("CommitNone", "Empty: the branch's latest commit when the run starts.");
					return FText::Format(LOCTEXT("CommitHelp", "Its latest: {0} {1}. Empty: whatever is latest when the run starts."),
						FText::FromString(PickerCommits[0].Sha), FText::FromString(PickerCommits[0].Message));
				}))
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 12, 0, 0)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 10, 0)
				[
					BenchUi::Button(LOCTEXT("UseIt", "Use it"), BenchUi::GoBtn, [this, Chosen]()
					{
						const FString Ref = Chosen();
						const TFunction<void(const FString&)> Set = PickerSet;
						PickerRepo.Reset();
						if (Set) Set(Ref);
						RebuildSetup();
					}, TAttribute<bool>::CreateLambda([Chosen]() { return !Chosen().IsEmpty(); }))
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
				[
					BenchUi::Small(TAttribute<FText>::CreateLambda([Chosen]()
					{
						const FString C = Chosen();
						return C.IsEmpty() ? LOCTEXT("ChooseSomething", "Pick a branch or PR, a commit, or both.")
							: FText::Format(LOCTEXT("WillUse", "The run uses {0}."), FText::FromString(C));
					}))
				]
			]
		];
}

// ---------------------------------------------------------------------------
// This machine

SFSDSBenchPage::EBox SFSDSBenchPage::BoxState(const FString& Part, FString* Why) const
{
	auto Say = [Why](EBox State, const FString& Text) { if (Why) *Why = Text; return State; };
	const FRunner* R = bRunner ? CurrentRunner() : nullptr;
	// Old or missing checks can't be trusted (bench_queue.rig, and a runner's the same); the why is above the list.
	if (bRunner ? (!R || !R->bKnown || R->bStale) : (!bRigKnown || bRigStale))
	{
		return Say(EBox::Unknown, FString());
	}
	const FPart* P = (bRunner ? R->Parts : Parts).Find(Part);
	if (!P) return Say(EBox::Unknown, TEXT("Not checked."));
	if (P->Status == TEXT("ready")) return Say(EBox::Ready, P->Reason);
	if (P->Status == TEXT("unavailable")) return Say(EBox::NotNow, P->Reason);
	return Say(EBox::Never, P->Reason);
}

const TArray<FString>& SFSDSBenchPage::Needs() const
{
	static const TArray<FString> None;
	if (bChecked) return CheckNeeds;
	const FPreset* P = Chosen();
	return P ? P->Needs : None;
}

FString SFSDSBenchPage::NeverHere() const
{
	TArray<FString> Out;
	for (const FString& Part : Needs())
	{
		FString Why;
		if (BoxState(Part, &Why) == EBox::Never) Out.Add(Why.IsEmpty() ? Part : Why);
	}
	return FString::Join(Out, TEXT("; "));
}

bool SFSDSBenchPage::CanQueue() const
{
	if (!Client.IsValid() || bLaunching || bSnapshotting || !Chosen() || !HasBenchmarks() || !NeverHere().IsEmpty()) return false;
	if (bRunner)
	{
		const FRunner* R = CurrentRunner();
		if (!bBwSignedIn || !R || !R->bMayLaunch) return false;
	}
	// Without the manifest the preset goes as it is, and the worker checks it.
	if (!bManifestKnown || !ManifestError.IsEmpty()) return true;
	return CheckDueAt <= 0.0 && bChecked && bCheckOk;
}

const SFSDSBenchPage::FPreset* SFSDSBenchPage::Chosen() const
{
	return Presets.FindByPredicate([this](const FPreset& P) { return P.Name == PresetName; });
}

// ---------------------------------------------------------------------------
// The backend

EActiveTimerReturnType SFSDSBenchPage::Poll(double Now, float Dt)
{
	const bool bActive = IsActive.Get(true);
	const double T = FPlatformTime::Seconds();
	if (bActive && !bWasActive)
	{
		FetchPresets();
		FetchManifest();
		NextQueue = NextRig = NextMachineCheck = NextBw = NextRunners = 0.0;
	}
	bWasActive = bActive;
	if (!bActive) return EActiveTimerReturnType::Continue;
	// The worker checks the machine every minute; without one, the page does.
	if (bQueueKnown && !bWorkerAlive && !bRunner && T >= NextMachineCheck) CheckMachine();
	if (T >= NextQueue) FetchQueue();
	if (T >= NextBw) FetchBenchweb();
	if (bBwSignedIn && T >= NextRunners) FetchRunners();
	if (bBwSigning && T >= NextSignInPoll) PollSignIn();
	if (T >= NextRig && !bRunner) FetchRig();
	if (CheckDueAt > 0.0 && T >= CheckDueAt) Check();
	return EActiveTimerReturnType::Continue;
}

FString SFSDSBenchPage::Unreachable(const FString& What, const FFSDSMcReply& R) const
{
	return R.Reached() ? FString::Printf(TEXT("%s: %s"), *What, *R.Error)
		: TEXT("Mission Control's backend isn't running (START brings it up).");
}

void SFSDSBenchPage::FetchPresets()
{
	if (!Client.IsValid()) { PresetsNote = TEXT("No Mission Control backend configured."); return; }
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Get(TEXT("/api/bench/presets"), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		SFSDSBenchPage* Page = Self.Get();
		const TSharedPtr<FJsonObject> O = R.Object();
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (!R.Ok() || !O.IsValid() || !O->TryGetArrayField(TEXT("checks"), List))
		{
			Page->PresetsNote = R.Ok() ? FString(TEXT("This backend is older than the page: START again to update it."))
				: Page->Unreachable(TEXT("Couldn't read the tests"), R);
			return;
		}
		Page->PresetsNote.Reset();
		Page->Presets.RemoveAll([](const FPreset& P) { return !P.bOwn; });
		int32 At = 0;
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			const TSharedPtr<FJsonObject>* PO = nullptr;
			if (!V.IsValid() || !V->TryGetObject(PO)) continue;
			FPreset P;
			(*PO)->TryGetStringField(TEXT("id"), P.Name);
			// A release is several jobs (the web queues them); Season is the weekly one.
			if ((*PO)->HasField(TEXT("part_of")) || P.Name == TEXT("season")) continue;
			(*PO)->TryGetStringField(TEXT("title"), P.Title);
			(*PO)->TryGetStringField(TEXT("about"), P.About);
			(*PO)->TryGetStringField(TEXT("error"), P.Error);
			const TSharedPtr<FJsonObject>* Spec = nullptr;
			if ((*PO)->TryGetObjectField(TEXT("spec"), Spec)) P.Spec = *Spec;
			(*PO)->TryGetStringArrayField(TEXT("needs"), P.Needs);
			if (P.Title.IsEmpty()) P.Title = P.Name;
			Page->Presets.Insert(MoveTemp(P), At++);   // before the saved ones
		}
		Page->Overrides.Reset();
		const TArray<TSharedPtr<FJsonValue>>* OList = nullptr;
		if (O->TryGetArrayField(TEXT("overrides"), OList))
		{
			for (const TSharedPtr<FJsonValue>& V : *OList)
			{
				const TSharedPtr<FJsonObject>* OO = nullptr;
				if (!V.IsValid() || !V->TryGetObject(OO)) continue;
				FOverride Ov;
				(*OO)->TryGetStringField(TEXT("name"), Ov.Name);
				(*OO)->TryGetStringField(TEXT("about"), Ov.About);
				(*OO)->TryGetStringField(TEXT("error"), Ov.Error);
				const TSharedPtr<FJsonObject>* Pl = nullptr;
				if ((*OO)->TryGetObjectField(TEXT("pipeline"), Pl)) Ov.Pipeline = *Pl;
				Page->Overrides.Add(MoveTemp(Ov));
			}
		}
		Page->ChosenOverrides.RemoveAll([Page](const FString& Name)
		{
			return !Page->Overrides.ContainsByPredicate([&Name](const FOverride& X) { return X.Name == Name && X.Error.IsEmpty(); });
		});
		if (Page->Presets.Num() == 0) Page->PresetsNote = TEXT("No tests in bench.yaml's checks.");
		Page->RebuildPresets();
		// Keep what is being edited; start from FirstPick otherwise.
		if (!Page->Chosen() || !Page->bEdited)
		{
			const FString Pick = Page->Chosen() ? Page->PresetName : Page->FirstPick();
			if (!Pick.IsEmpty()) Page->PickPreset(Pick);
		}
		else
		{
			Page->RebuildForm();
		}
	});
}

void SFSDSBenchPage::FetchManifest()
{
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Get(TEXT("/api/bench/manifest"), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		const TSharedPtr<FJsonObject> O = R.Object();
		Self->bManifestKnown = true;
		if (!R.Ok() || !O.IsValid())
		{
			// An older backend has no /api/bench/manifest: 404.
			Self->ManifestError = R.Code == 404 ? TEXT("this backend is older than the page: START again to update it.")
				: Self->Unreachable(TEXT("couldn't read it"), R);
			Self->RebuildForm();
			return;
		}
		Self->ManifestError.Reset();
		O->TryGetStringField(TEXT("error"), Self->ManifestError);
		Self->Benches.Reset();
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (O->TryGetArrayField(TEXT("benchmarks"), List))
		{
			for (const TSharedPtr<FJsonValue>& V : *List)
			{
				const TSharedPtr<FJsonObject>* BO = nullptr;
				if (!V.IsValid() || !V->TryGetObject(BO)) continue;
				FBench B;
				(*BO)->TryGetStringField(TEXT("name"), B.Name);
				(*BO)->TryGetStringField(TEXT("title"), B.Title);
				(*BO)->TryGetStringField(TEXT("description"), B.Description);
				(*BO)->TryGetStringField(TEXT("bags"), B.Bags);   // null: takes no bags
				(*BO)->TryGetStringArrayField(TEXT("parts"), B.Parts);
				const TArray<TSharedPtr<FJsonValue>>* SList = nullptr;
				if ((*BO)->TryGetArrayField(TEXT("settings"), SList))
				{
					for (const TSharedPtr<FJsonValue>& SV : *SList)
					{
						const TSharedPtr<FJsonObject>* SO = nullptr;
						if (!SV.IsValid() || !SV->TryGetObject(SO)) continue;
						FSetting S;
						(*SO)->TryGetStringField(TEXT("name"), S.Name);
						(*SO)->TryGetStringField(TEXT("type"), S.Type);
						(*SO)->TryGetStringField(TEXT("help"), S.Help);
						(*SO)->TryGetStringArrayField(TEXT("choices"), S.Choices);
						B.Settings.Add(MoveTemp(S));
					}
				}
				if (B.Title.IsEmpty()) B.Title = B.Name;
				Self->Benches.Add(MoveTemp(B));
			}
		}
		Self->BagsByKind.Reset();
		const TSharedPtr<FJsonObject>* Bags = nullptr;
		if (O->TryGetObjectField(TEXT("bags"), Bags))
		{
			for (const auto& KV : (*Bags)->Values)
			{
				TArray<FString> Names;
				TMap<FString, double> Recorded;
				const TArray<TSharedPtr<FJsonValue>>* L = nullptr;
				if (KV.Value.IsValid() && KV.Value->TryGetArray(L))
				{
					for (const auto& BV : *L)
					{
						const TSharedPtr<FJsonObject>* BagO = nullptr;
						FString Name;
						if (BV.IsValid() && BV->TryGetObject(BagO) && (*BagO)->TryGetStringField(TEXT("name"), Name))
						{
							double When = 0.0;
							(*BagO)->TryGetNumberField(TEXT("recorded"), When);
							Recorded.Add(Name, When);
							Names.Add(Name);
						}
					}
				}
				Names.StableSort([&Recorded](const FString& A, const FString& B) { return Recorded[A] > Recorded[B]; });
				Self->BagsByKind.Add(FString(*KV.Key), MoveTemp(Names));
			}
		}
		Self->Missions.Reset();
		Self->TrackNames.Reset();
		O->TryGetStringArrayField(TEXT("missions"), Self->Missions);
		O->TryGetStringArrayField(TEXT("tracks"), Self->TrackNames);
		Self->PipelineRepo.Reset();
		O->TryGetStringField(TEXT("pipeline_repo"), Self->PipelineRepo);
		Self->IfssimRepo.Reset();
		const TSharedPtr<FJsonObject>* Repos = nullptr;
		const TSharedPtr<FJsonObject>* Ifssim = nullptr;
		if (O->TryGetObjectField(TEXT("repos"), Repos) && (*Repos)->TryGetObjectField(TEXT("ifssim"), Ifssim))
		{
			(*Ifssim)->TryGetStringField(TEXT("github"), Self->IfssimRepo);
		}
		Self->Firmware.Reset();
		Self->HilBoards.Reset();
		Self->VhilSystems.Reset();
		const TSharedPtr<FJsonObject>* BoardsDoc = nullptr;
		if (O->TryGetObjectField(TEXT("boards"), BoardsDoc))
		{
			const TSharedPtr<FJsonObject>* Fw = nullptr;
			if ((*BoardsDoc)->TryGetObjectField(TEXT("firmware"), Fw))
			{
				for (const auto& KV : (*Fw)->Values)
				{
					const TSharedPtr<FJsonObject>* FO = nullptr;
					if (!KV.Value.IsValid() || !KV.Value->TryGetObject(FO)) continue;
					FFirmware F;
					(*FO)->TryGetStringField(TEXT("repo"), F.Repo);
					(*FO)->TryGetStringField(TEXT("default"), F.Default);
					Self->Firmware.Add(FString(*KV.Key), F);
				}
			}
			(*BoardsDoc)->TryGetStringArrayField(TEXT("hil"), Self->HilBoards);
			const TSharedPtr<FJsonObject>* Vhil = nullptr;
			if ((*BoardsDoc)->TryGetObjectField(TEXT("vhil"), Vhil))
			{
				for (const auto& KV : (*Vhil)->Values)
				{
					TArray<FString> L;
					const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
					if (KV.Value.IsValid() && KV.Value->TryGetArray(A)) for (const auto& V : *A) L.Add(V->AsString());
					Self->VhilSystems.Emplace(FString(*KV.Key), MoveTemp(L));
				}
			}
		}
		Self->MissionTracks.Reset();
		const TSharedPtr<FJsonObject>* Own = nullptr;
		if (O->TryGetObjectField(TEXT("mission_tracks"), Own))
		{
			for (const auto& KV : (*Own)->Values)
			{
				TArray<FString> L;
				const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
				if (KV.Value.IsValid() && KV.Value->TryGetArray(A)) for (const auto& V : *A) L.Add(V->AsString());
				Self->MissionTracks.Add(FString(*KV.Key), MoveTemp(L));
			}
		}
		if (!Self->bEdited) { Self->FillBags(); Self->CheckDueAt = FPlatformTime::Seconds(); }
		Self->RebuildForm();
	});
}

void SFSDSBenchPage::Check()
{
	CheckDueAt = 0.0;
	if (!Client.IsValid() || !HasBenchmarks())
	{
		bChecked = true;
		bCheckOk = false;
		CheckErrors = { TEXT("Pick what to test.") };
		CheckNeeds.Reset();
		return;
	}
	const int32 Serial = ++CheckSerial;
	FetchName();
	FetchEstimate();
	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetObjectField(TEXT("spec"), BuildSpec());
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Post(TEXT("/api/bench/check"), Body, [Weak, Serial](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid() || Serial != Self->CheckSerial) return;   // an older check: the draft changed since
		const TSharedPtr<FJsonObject> O = R.Object();
		Self->bChecked = true;
		Self->bCheckOk = false;
		Self->CheckRuns = 0;
		Self->CheckErrors.Reset();
		Self->CheckLabels.Reset();
		Self->CheckLines.Reset();
		// An invalid draft answers {"ok": false, "errors": [...]}, which the client calls a failure.
		if (!O.IsValid() || !O->HasField(TEXT("errors")))
		{
			Self->CheckErrors.Add(Self->Unreachable(TEXT("Couldn't check it"), R));
			return;
		}
		O->TryGetBoolField(TEXT("ok"), Self->bCheckOk);
		O->TryGetStringArrayField(TEXT("errors"), Self->CheckErrors);
		O->TryGetStringArrayField(TEXT("labels"), Self->CheckLabels);
		O->TryGetStringArrayField(TEXT("needs"), Self->CheckNeeds);
		O->TryGetStringArrayField(TEXT("lines"), Self->CheckLines);
		O->TryGetNumberField(TEXT("jobs"), Self->CheckJobs);
		if (!O->TryGetNumberField(TEXT("runs"), Self->CheckRuns)) Self->CheckRuns = Self->CheckJobs;   // an older backend
	});
}

void SFSDSBenchPage::RebuildPresets()
{
	if (!PresetBox.IsValid() || !OwnBox.IsValid()) return;
	PresetBox->ClearChildren();
	OwnBox->ClearChildren();
	bool bHeaded = false;
	for (const FPreset& P : Presets)
	{
		if (P.bOwn && !bHeaded)
		{
			bHeaded = true;
			OwnBox->AddSlot().VAlign(VAlign_Center).Padding(0, 0, 4, 0) [ BenchUi::Small(LOCTEXT("Saved", "Saved presets")) ];
		}
		const TSharedRef<SWidget> Card = BenchUi::Choice(FText::FromString(P.Title), [this, Name = P.Name]() { return PresetName == Name; },
			[this, Name = P.Name]() { PickPreset(Name); }, FText::FromString(P.About), true, P.bOwn ? 10 : 12);
		(P.bOwn ? OwnBox : PresetBox)->AddSlot() [ Card ];
	}
	// The picked preset went (signed out, deleted on the benchweb): back to the starting test.
	if (!PresetName.IsEmpty() && !Chosen() && Presets.Num() > 0) PickPreset(FirstPick());
}

FString SFSDSBenchPage::FirstPick() const
{
	// Planning and control needs no recorded bag, so it can be queued at once.
	if (Presets.ContainsByPredicate([](const FPreset& P) { return P.Name == TEXT("planning-control"); })) return TEXT("planning-control");
	return Presets.Num() > 0 ? Presets[0].Name : FString();
}

void SFSDSBenchPage::FetchOwnPresets()
{
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Get(TEXT("/api/bench/benchweb/checks"), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		const TSharedPtr<FJsonObject> O = R.Object();
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (!Self.IsValid() || !R.Ok() || !O.IsValid() || !O->TryGetArrayField(TEXT("checks"), List)) return;
		Self->Presets.RemoveAll([](const FPreset& P) { return P.bOwn; });
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			const TSharedPtr<FJsonObject>* PO = nullptr;
			const TSharedPtr<FJsonObject>* Spec = nullptr;
			if (!V.IsValid() || !V->TryGetObject(PO) || !(*PO)->TryGetObjectField(TEXT("spec"), Spec)) continue;
			FPreset P;
			(*PO)->TryGetStringField(TEXT("id"), P.Name);
			(*PO)->TryGetStringField(TEXT("title"), P.Title);
			(*PO)->TryGetBoolField(TEXT("mine"), P.bMine);
			P.bOwn = true;
			P.About = P.bMine ? TEXT("Your preset, saved on the benchweb.") : TEXT("A team preset, saved on the benchweb.");
			P.Spec = *Spec;
			Self->Presets.Add(MoveTemp(P));
		}
		Self->RebuildPresets();
	});
}

void SFSDSBenchPage::FetchRig()
{
	NextRig = FPlatformTime::Seconds() + BenchUi::RigEveryS;
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Get(TEXT("/api/bench/rig"), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		const TSharedPtr<FJsonObject> O = R.Object();
		if (!R.Ok() || !O.IsValid())
		{
			Self->bRigKnown = false;
			Self->RigReason = R.Reached() ? R.Error : TEXT("the backend isn't running");
			return;
		}
		Self->bRigKnown = false;
		O->TryGetBoolField(TEXT("known"), Self->bRigKnown);
		Self->bRigStale = true;
		O->TryGetBoolField(TEXT("stale"), Self->bRigStale);
		Self->RigReason.Reset();
		O->TryGetStringField(TEXT("reason"), Self->RigReason);
		Self->RigId.Reset();
		O->TryGetStringField(TEXT("id"), Self->RigId);
		Self->RigAge = 0.0;
		O->TryGetNumberField(TEXT("age_s"), Self->RigAge);
		Self->Code.Reset();
		const TSharedPtr<FJsonObject>* CodeObj = nullptr;
		if (O->TryGetObjectField(TEXT("code"), CodeObj))
		{
			for (const auto& KV : (*CodeObj)->Values)
			{
				const TSharedPtr<FJsonObject>* CO = nullptr;
				if (!KV.Value.IsValid() || !KV.Value->TryGetObject(CO)) continue;
				FCode C;
				(*CO)->TryGetStringField(TEXT("commit"), C.Commit);
				(*CO)->TryGetStringField(TEXT("branch"), C.Branch);   // null: a pinned submodule
				(*CO)->TryGetBoolField(TEXT("dirty"), C.bDirty);
				Self->Code.Add(FString(*KV.Key), C);
			}
		}
		Self->Parts.Reset();
		const TSharedPtr<FJsonObject>* PartsObj = nullptr;
		if (O->TryGetObjectField(TEXT("parts"), PartsObj))
		{
			for (const auto& KV : (*PartsObj)->Values)
			{
				const TSharedPtr<FJsonObject>* PO = nullptr;
				if (!KV.Value.IsValid() || !KV.Value->TryGetObject(PO)) continue;
				FPart P;
				(*PO)->TryGetStringField(TEXT("status"), P.Status);
				(*PO)->TryGetStringField(TEXT("reason"), P.Reason);
				Self->Parts.Add(FString(*KV.Key), MoveTemp(P));
			}
		}
	});
}

void SFSDSBenchPage::FetchQueue()
{
	NextQueue = FPlatformTime::Seconds() + BenchUi::QueueEveryS;
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Get(TEXT("/api/bench/queue"), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		const TSharedPtr<FJsonObject> O = R.Object();
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (!R.Ok() || !O.IsValid() || !O->TryGetArrayField(TEXT("jobs"), List)) return;   // keep what's shown; try again next poll

		Self->bQueueKnown = true;
		const TSharedPtr<FJsonObject>* W = nullptr;
		const bool bWasAlive = Self->bWorkerAlive;
		Self->bWorkerAlive = Self->bWorkerStopping = false;
		if (O->TryGetObjectField(TEXT("worker"), W))
		{
			(*W)->TryGetBoolField(TEXT("alive"), Self->bWorkerAlive);
			(*W)->TryGetBoolField(TEXT("stopping"), Self->bWorkerStopping);
			(*W)->TryGetStringField(TEXT("host"), Self->WorkerHost);
			(*W)->TryGetNumberField(TEXT("pid"), Self->WorkerPid);
		}
		if (Self->bWorkerAlive)
		{
			Self->WorkerStartingUntil = 0.0;
			if (!bWasAlive) Self->FetchRig();   // its first checks
		}
		TArray<FJob> Jobs;
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			const TSharedPtr<FJsonObject>* JO = nullptr;
			if (!V.IsValid() || !V->TryGetObject(JO)) continue;
			FJob J;
			(*JO)->TryGetStringField(TEXT("id"), J.Id);
			(*JO)->TryGetStringField(TEXT("name"), J.Name);
			(*JO)->TryGetStringField(TEXT("state"), J.State);
			(*JO)->TryGetStringField(TEXT("created"), J.Created);
			(*JO)->TryGetStringField(TEXT("requested_by"), J.RequestedBy);
			(*JO)->TryGetBoolField(TEXT("cancel_requested"), J.bCancelRequested);
			(*JO)->TryGetStringField(TEXT("target"), J.Target);
			(*JO)->TryGetStringField(TEXT("runner"), J.Runner);
			(*JO)->TryGetStringField(TEXT("url"), J.Url);
			(*JO)->TryGetBoolField(TEXT("keep_in_benchweb"), J.bAsksKeep);
			const TSharedPtr<FJsonObject>* Kp = nullptr;
			if ((*JO)->TryGetObjectField(TEXT("keep"), Kp))
			{
				(*Kp)->TryGetBoolField(TEXT("uploading"), J.bKeepUploading);
				(*Kp)->TryGetStringField(TEXT("error"), J.KeepError);
				(*Kp)->TryGetBoolField(TEXT("retry"), J.bKeepRetries);
			}
			const TSharedPtr<FJsonObject>* Fx = nullptr;
			if ((*JO)->TryGetObjectField(TEXT("foxglove"), Fx))
			{
				(*Fx)->TryGetStringField(TEXT("state"), J.FoxState);
				(*Fx)->TryGetStringField(TEXT("url"), J.FoxUrl);
				(*Fx)->TryGetStringField(TEXT("error"), J.FoxError);
				(*Fx)->TryGetStringField(TEXT("last"), J.FoxLast);
			}
			const TSharedPtr<FJsonObject>* St = nullptr;
			if ((*JO)->TryGetObjectField(TEXT("status"), St))
			{
				// null fields (current, waiting) read as empty
				(*St)->TryGetStringField(TEXT("current"), J.Current);
				(*St)->TryGetStringField(TEXT("waiting"), J.Waiting);
				(*St)->TryGetStringField(TEXT("error"), J.Error);
				(*St)->TryGetNumberField(TEXT("done"), J.Done);
				(*St)->TryGetNumberField(TEXT("total"), J.Total);
			}
			Jobs.Add(MoveTemp(J));
		}
		// Rebuild only on a change: a rebuild under the cursor eats a click.
		FString Shown;
		for (const FJob& J : Jobs)
		{
			Shown += FString::Printf(TEXT("%s|%s|%d/%d|%s|%s|%s|%d|%s|%d|%s|%s|%s|%s|%s\n"), *J.Id, *J.State, J.Done, J.Total, *J.Current,
				*J.Waiting, *J.Error, J.bCancelRequested ? 1 : 0, *J.Url, J.bKeepUploading ? 1 : 0, *J.KeepError,
				*J.FoxState, *J.FoxUrl, *J.FoxError, *J.FoxLast);
		}
		Self->Jobs = MoveTemp(Jobs);
		if (Shown != Self->JobsShown || Self->QueueList->NumSlots() == 0)
		{
			Self->JobsShown = Shown;
			Self->RebuildQueue();
		}
	}, 15.f);
}

void SFSDSBenchPage::Launch()
{
	if (!CanQueue()) return;
	if (bRunner) { LaunchOnRunner(); return; }
	bLaunching = true;
	SetNote(FString(), false);
	const FString Name = SpecName();
	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetObjectField(TEXT("spec"), BuildSpec());
	Body->SetStringField(TEXT("target"), TEXT("local"));
	Body->SetBoolField(TEXT("keep"), bBwSignedIn && !bKeepLocal);
	Body->SetStringField(TEXT("name"), Name);
	Body->SetStringField(TEXT("requested_by"), FString::Printf(TEXT("%s@%s"), FPlatformProcess::UserName(), FPlatformProcess::ComputerName()));
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Post(TEXT("/api/bench/launch"), Body, [Weak, Name](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		Self->bLaunching = false;
		const TSharedPtr<FJsonObject> O = R.Object();
		if (!R.Ok() || !O.IsValid())
		{
			Self->SetNote(Self->Unreachable(FString::Printf(TEXT("Couldn't queue %s"), *Name), R), true);
			return;
		}
		bool bWorker = false;
		O->TryGetBoolField(TEXT("worker_running"), bWorker);
		Self->bKeepLocal = false;   // "this one": the next run uploads again
		Self->SetNote(bWorker ? FString::Printf(TEXT("Queued %s."), *Name)
			: FString::Printf(TEXT("Queued %s. It waits for the worker: Start worker, on the right."), *Name), false);
		Self->FetchQueue();
	});
}

bool SFSDSBenchPage::UsesWorkingCopy() const
{
	return CodeRef(TEXT("ifssim")).IsEmpty() || CodeRef(TEXT("pipeline")).IsEmpty();
}

void SFSDSBenchPage::LaunchOnRunner()
{
	SetNote(FString(), false);
	if (!UsesWorkingCopy()) { PostLaunch(FString()); return; }
	// The host takes the snapshot: it has the checkout and the git credentials (the backend's container has neither).
	const FString Repo = RepoDir();
	bool bLoginOk = !BwLogin.IsEmpty();
	for (const TCHAR C : BwLogin) bLoginOk = bLoginOk && (FChar::IsAlnum(C) || C == TEXT('-'));   // it goes into a shell line
	if (Repo.IsEmpty() || !bLoginOk)
	{
		SetNote(Repo.IsEmpty() ? TEXT("The IFSSIM folder isn't set: START once to set it up.") : TEXT("Sign in to the benchweb again: its login isn't usable."), true);
		return;
	}
	SnapshotId = FGuid::NewGuid().ToString(EGuidFormats::Digits);
	FString Error;
#if PLATFORM_WINDOWS
	// With Windows' own Python and git, not WSL's: WSL's git doesn't see the checkout's
	// core.autocrlf (every text file looks changed, CRLF went into the snapshot) and has no
	// Git LFS (every map and asset looked changed and was added whole), nor the credentials.
	// launch.snapshot needs only the standard library.
	if (!BenchUi::LaunchWindowsPython(Repo,
		FString::Printf(TEXT("-m launch.snapshot --user %s --id %s --json"), *BwLogin, *SnapshotId),
		TEXT("snapshot.out"), Error))
#else
	if (!BenchUi::LaunchInRepo(Repo, TEXT("fsds-snap-"),
		FString::Printf(TEXT("exec python3 tools/sim_benchmark/run_spec.py --snapshot --user %s --id %s --json > /dev/null 2>> tools/sim_benchmark/results/.bench/snapshot.out"),
			*BwLogin, *SnapshotId), Error))
#endif
	{
		SetNote(FString::Printf(TEXT("Couldn't snapshot your working copy: %s"), *Error), true);
		return;
	}
	bSnapshotting = true;
	SetNote(TEXT("Snapshotting your working copy (uncommitted files too) and pushing it to GitHub..."), false);
	const FString Id = SnapshotId;
	const double Deadline = FPlatformTime::Seconds() + 180.0;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	TSharedRef<TFunction<EActiveTimerReturnType(double, float)>> Tick = MakeShared<TFunction<EActiveTimerReturnType(double, float)>>();
	*Tick = [Weak, Id, Deadline](double, float) -> EActiveTimerReturnType
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid() || Self->SnapshotId != Id || !Self->bSnapshotting) return EActiveTimerReturnType::Stop;
		if (FPlatformTime::Seconds() > Deadline)
		{
			Self->bSnapshotting = false;
			Self->SetNote(FString::Printf(TEXT("The snapshot didn't finish: see %s."), *FPaths::Combine(Self->RepoDir(), TEXT("tools/sim_benchmark/results/.bench/snapshot.out"))), true);
			return EActiveTimerReturnType::Stop;
		}
		Self->Client->Get(TEXT("/api/bench/benchweb/snapshot"), [Weak, Id](const FFSDSMcReply& R)
		{
			TSharedPtr<SFSDSBenchPage> S = Weak.Pin();
			const TSharedPtr<FJsonObject> O = R.Object();
			if (!S.IsValid() || !O.IsValid() || S->SnapshotId != Id || !S->bSnapshotting) return;
			FString Got, State, Err;
			O->TryGetStringField(TEXT("id"), Got);
			O->TryGetStringField(TEXT("state"), State);
			if (Got != Id || State == TEXT("running") || State.IsEmpty()) return;
			S->bSnapshotting = false;
			if (State == TEXT("done")) { S->PostLaunch(Id); return; }
			O->TryGetStringField(TEXT("error"), Err);
			S->SetNote(FString::Printf(TEXT("Couldn't snapshot your working copy: %s"), *Err), true);
		});
		return EActiveTimerReturnType::Continue;
	};
	RegisterActiveTimer(1.5f, FWidgetActiveTimerDelegate::CreateLambda([Tick](double T, float D) { return (*Tick)(T, D); }));
}

void SFSDSBenchPage::PostLaunch(const FString& SnapshotIdIn)
{
	bLaunching = true;
	const FString Name = SpecName();
	const FRunner* R = CurrentRunner();
	const FString RunnerName = R ? R->Name : FString(TEXT("the runner"));
	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	const TSharedRef<FJsonObject> Spec = BuildSpec();
	if (!bNameTouched) Spec->RemoveField(TEXT("name"));
	Body->SetObjectField(TEXT("spec"), Spec);
	Body->SetStringField(TEXT("target"), TEXT("runner"));
	if (const FPreset* P = Chosen()) Body->SetStringField(TEXT("check"), P->Name);
	Body->SetNumberField(TEXT("runner"), RunnerId);
	if (!SnapshotIdIn.IsEmpty()) Body->SetStringField(TEXT("snapshot"), SnapshotIdIn);
	if (bNameTouched) Body->SetStringField(TEXT("name"), Name);
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Post(TEXT("/api/bench/launch"), Body, [Weak, Name, RunnerName](const FFSDSMcReply& R2)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		Self->bLaunching = false;
		if (!R2.Ok() || !R2.Object().IsValid())
		{
			Self->SetNote(Self->Unreachable(FString::Printf(TEXT("Couldn't queue %s"), *Name), R2), true);
			return;
		}
		Self->SetNote(FString::Printf(TEXT("Queued %s on %s: it is in the queue on the right."), *Name, *RunnerName), false);
		Self->FetchQueue();
	});
}

// ---------------------------------------------------------------------------
// The benchweb

const SFSDSBenchPage::FRunner* SFSDSBenchPage::CurrentRunner() const
{
	return Runners.FindByPredicate([this](const FRunner& R) { return R.Id == RunnerId; });
}

void SFSDSBenchPage::PickTarget(int32 Id)
{
	RunnerId = Id;
	bRunner = Id != 0;
	if (!bRunner) FetchRig(); else NextRunners = 0.0;
	RebuildSetup();
	RebuildTarget();
	Edited();
}

void SFSDSBenchPage::FetchBenchweb()
{
	NextBw = FPlatformTime::Seconds() + 5.0;
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Get(TEXT("/api/bench/benchweb"), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		const TSharedPtr<FJsonObject> O = R.Object();
		if (!Self.IsValid() || !R.Ok() || !O.IsValid()) return;
		const bool bWas = Self->bBwSignedIn;
		Self->bBwKnown = true;
		Self->bBwSignedIn = false;
		O->TryGetBoolField(TEXT("signed_in"), Self->bBwSignedIn);
		Self->BwLogin.Reset();
		O->TryGetStringField(TEXT("login"), Self->BwLogin);
		FString Url;
		if (O->TryGetStringField(TEXT("url"), Url) && !Url.IsEmpty() && Self->BwUrlText.IsEmpty()) Self->BwUrlText = Url;
		Self->BwUrl = Url;
		if (Self->bBwSignedIn != bWas)
		{
			if (Self->bBwSignedIn) Self->FetchOwnPresets();
			else
			{
				Self->Presets.RemoveAll([](const FPreset& P) { return P.bOwn; });
				Self->RebuildPresets();
			}
			if (!Self->bBwSignedIn && Self->bRunner) Self->PickTarget(0);
			Self->NextRunners = 0.0;
			Self->RebuildTarget();
		}
	});
}

void SFSDSBenchPage::FetchRunners()
{
	NextRunners = FPlatformTime::Seconds() + 10.0;
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Get(TEXT("/api/bench/benchweb/runners"), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		const TSharedPtr<FJsonObject> O = R.Object();
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (!R.Ok() || !O.IsValid() || !O->TryGetArrayField(TEXT("runners"), List))
		{
			Self->RunnersError = R.Reached() ? R.Error : TEXT("the backend isn't running");
			return;
		}
		Self->RunnersError.Reset();
		TArray<FRunner> Out;
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			const TSharedPtr<FJsonObject>* RO = nullptr;
			if (!V.IsValid() || !V->TryGetObject(RO)) continue;
			FRunner Run;
			double Id = 0.0;
			(*RO)->TryGetNumberField(TEXT("id"), Id);
			Run.Id = (int32)Id;
			(*RO)->TryGetStringField(TEXT("name"), Run.Name);
			(*RO)->TryGetBoolField(TEXT("online"), Run.bOnline);
			(*RO)->TryGetBoolField(TEXT("may_launch"), Run.bMayLaunch);
			(*RO)->TryGetBoolField(TEXT("known"), Run.bKnown);
			(*RO)->TryGetBoolField(TEXT("stale"), Run.bStale);
			(*RO)->TryGetStringField(TEXT("reason"), Run.Reason);
			(*RO)->TryGetNumberField(TEXT("age_s"), Run.AgeS);
			const TSharedPtr<FJsonObject>* PartsObj = nullptr;
			if ((*RO)->TryGetObjectField(TEXT("parts"), PartsObj))
			{
				for (const auto& KV : (*PartsObj)->Values)
				{
					const TSharedPtr<FJsonObject>* PO = nullptr;
					if (!KV.Value.IsValid() || !KV.Value->TryGetObject(PO)) continue;
					FPart P;
					(*PO)->TryGetStringField(TEXT("status"), P.Status);
					(*PO)->TryGetStringField(TEXT("reason"), P.Reason);
					Run.Parts.Add(FString(*KV.Key), MoveTemp(P));
				}
			}
			Out.Add(MoveTemp(Run));
		}
		FString Was, Now;
		for (const FRunner& A : Self->Runners) Was += FString::Printf(TEXT("%d%s%d%d|"), A.Id, *A.Name, A.bOnline, A.bMayLaunch);
		for (const FRunner& A : Out) Now += FString::Printf(TEXT("%d%s%d%d|"), A.Id, *A.Name, A.bOnline, A.bMayLaunch);
		Self->Runners = MoveTemp(Out);
		Self->bRunnersKnown = true;
		if (Was != Now) Self->RebuildTarget();
	});
}

void SFSDSBenchPage::StartSignIn()
{
	if (!Client.IsValid()) return;
	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetStringField(TEXT("url"), BwUrlText.TrimStartAndEnd());
	BwError.Reset();
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Post(TEXT("/api/bench/benchweb/signin"), Body, [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		const TSharedPtr<FJsonObject> O = R.Object();
		if (!R.Ok() || !O.IsValid())
		{
			Self->BwError = R.Reached() ? R.Error : TEXT("the backend isn't running");
			Self->RebuildTarget();
			return;
		}
		O->TryGetStringField(TEXT("user_code"), Self->BwUserCode);
		O->TryGetStringField(TEXT("verification_uri"), Self->BwUri);
		Self->bBwSigning = true;
		Self->NextSignInPoll = FPlatformTime::Seconds() + 5.0;
		FPlatformProcess::LaunchURL(*Self->BwUri, nullptr, nullptr);   // GitHub's page: type the code there
		Self->RebuildTarget();
	});
}

void SFSDSBenchPage::PollSignIn()
{
	NextSignInPoll = FPlatformTime::Seconds() + 4.0;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Get(TEXT("/api/bench/benchweb/signin"), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		const TSharedPtr<FJsonObject> O = R.Object();
		if (!Self.IsValid() || !O.IsValid()) return;
		FString State;
		O->TryGetStringField(TEXT("state"), State);
		if (State == TEXT("pending")) return;
		Self->bBwSigning = false;
		if (State == TEXT("failed")) O->TryGetStringField(TEXT("error"), Self->BwError);
		else Self->BwError.Reset();
		if (State == TEXT("signed_in")) { Self->bBwOpen = false; Self->NextBw = 0.0; Self->NextRunners = 0.0; Self->NextQueue = 0.0; }
		Self->RebuildTarget();
	});
}

void SFSDSBenchPage::SignOut()
{
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Post(TEXT("/api/bench/benchweb/signout"), MakeShared<FJsonObject>(), [Weak](const FFSDSMcReply&)
	{
		if (TSharedPtr<SFSDSBenchPage> Self = Weak.Pin())
		{
			Self->bBwSignedIn = false;
			Self->Runners.Reset();
			if (Self->bRunner) Self->PickTarget(0);
			Self->NextQueue = 0.0;
			Self->RebuildTarget();
		}
	});
}

void SFSDSBenchPage::KeepInBenchweb(const FString& Id)
{
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	SetNote(FString::Printf(TEXT("Uploading %s's results to the benchweb..."), *Id), false);
	Client->Post(FString::Printf(TEXT("/api/bench/benchweb/keep/%s"), *FFSDSMissionControlClient::EncodeSegment(Id)),
		MakeShared<FJsonObject>(), [Weak, Id](const FFSDSMcReply& R)
		{
			TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
			if (!Self.IsValid()) return;
			if (!R.Ok()) Self->SetNote(Self->Unreachable(FString::Printf(TEXT("Couldn't upload %s"), *Id), R), true);
			else Self->SetNote(FString::Printf(TEXT("%s is in the benchweb."), *Id), false);
			Self->FetchQueue();
		}, 900.f);   // the reports, the bundle and the upload, after any upload already going
}

void SFSDSBenchPage::StartFoxglove(const FString& Id)
{
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	SetNote(FString::Printf(TEXT("Opening Foxglove on %s through the benchweb..."), *Id), false);
	Client->Post(FString::Printf(TEXT("/api/bench/benchweb/foxglove/%s"), *FFSDSMissionControlClient::EncodeSegment(Id)),
		MakeShared<FJsonObject>(), [Weak, Id](const FFSDSMcReply& R)
		{
			TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
			if (!Self.IsValid()) return;
			if (!R.Ok()) Self->SetNote(Self->Unreachable(FString::Printf(TEXT("Couldn't open Foxglove on %s"), *Id), R), true);
			else Self->SetNote(TEXT("Foxglove: open a Foxglove WebSocket connection to ws://localhost:8767."), false);
			Self->FetchQueue();
		});
}

void SFSDSBenchPage::StopFoxglove()
{
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Post(TEXT("/api/bench/benchweb/foxglove-stop"), MakeShared<FJsonObject>(), [Weak](const FFSDSMcReply& R)
		{
			if (TSharedPtr<SFSDSBenchPage> Self = Weak.Pin()) Self->FetchQueue();
		});
}

/** The Target choice (this machine, each runner) and the sign-in card under the QUEUE bar. */
void SFSDSBenchPage::RebuildTarget()
{
	if (TargetBox.IsValid())
	{
		TargetBox->ClearChildren();
		TargetBox->AddSlot().AutoWidth().Padding(0, 0, 4, 0)
		[
			BenchUi::Choice(LOCTEXT("Local", "This machine"), [this]() { return !bRunner; }, [this]() { if (bRunner) PickTarget(0); })
		];
		for (const FRunner& R : Runners)
		{
			const int32 Id = R.Id;
			const FText Label = R.bOnline ? FText::FromString(R.Name) : FText::Format(LOCTEXT("RunnerOffline", "{0} (offline)"), FText::FromString(R.Name));
			TargetBox->AddSlot().AutoWidth().Padding(0, 0, 4, 0)
			[
				BenchUi::Choice(Label, [this, Id]() { return bRunner && RunnerId == Id; }, [this, Id]() { PickTarget(Id); },
					FText::FromString(R.bMayLaunch ? FString::Printf(TEXT("Runs on %s through the benchweb."), *R.Name) : FString::Printf(TEXT("%s only takes its owner's jobs."), *R.Name)),
					R.bMayLaunch)
			];
		}
		if (bBwSignedIn)
		{
			TargetBox->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(6, 0, 4, 0)
			[
				SNew(STextBlock).Text(FText::Format(LOCTEXT("BwAs", "benchweb: {0}"), FText::FromString(BwLogin)))
					.Font(BenchUi::Font(9)).ColorAndOpacity(BenchUi::Muted)
			];
			TargetBox->AddSlot().AutoWidth().Padding(0, 0, 8, 0)
			[
				BenchUi::Button(LOCTEXT("BwSignOut", "Sign out"), BenchUi::PlainBtn, [this]() { SignOut(); })
			];
			TargetBox->AddSlot().AutoWidth()
			[
				SNew(SBox).Visibility_Lambda([this]() { return bRunner ? EVisibility::Collapsed : EVisibility::Visible; })
				[
					BenchUi::Choice(LOCTEXT("KeepOnPc", "Keep this one on my PC"), [this]() { return bKeepLocal; }, [this]() { bKeepLocal = !bKeepLocal; },
						LOCTEXT("KeepOnPcTip", "Off: when this local run finishes, its results are uploaded to the benchweb, or when the benchweb can "
							"next be reached. On: they stay on this PC."))
				]
			];
		}
		else
		{
			TargetBox->AddSlot().AutoWidth().Padding(6, 0, 0, 0)
			[
				BenchUi::Button(LOCTEXT("BwSignIn", "Sign in to the benchweb"), BenchUi::PlainBtn, [this]() { bBwOpen = !bBwOpen; RebuildTarget(); })
			];
		}
	}
	if (!BwBox.IsValid()) return;
	BwBox->ClearChildren();
	if (bBwSignedIn || (!bBwOpen && BwError.IsEmpty())) return;
	TSharedRef<SVerticalBox> Card = SNew(SVerticalBox);
	if (bBwSigning)
	{
		Card->AddSlot().AutoHeight()
		[
			SNew(STextBlock)
			.Text(FText::Format(LOCTEXT("BwCode", "Type {0} at {1}: it was opened in your browser. This page signs in when you approve it."),
				FText::FromString(BwUserCode), FText::FromString(BwUri)))
			.Font(BenchUi::Font(11, TEXT("Bold"))).ColorAndOpacity(BenchUi::Accent).AutoWrapText(true)
		];
		Card->AddSlot().AutoHeight().Padding(0, 6, 0, 0)
		[
			BenchUi::Button(LOCTEXT("BwOpenGitHub", "Open GitHub again"), BenchUi::PlainBtn, [this]() { FPlatformProcess::LaunchURL(*BwUri, nullptr, nullptr); })
		];
	}
	else
	{
		Card->AddSlot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 8, 0)
			[
				SNew(STextBlock).Text(LOCTEXT("BwAddress", "Benchweb address")).Font(BenchUi::Font(10, TEXT("Bold"))).ColorAndOpacity(BenchUi::Ink)
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).Padding(0, 0, 8, 0)
			[
				SNew(SEditableTextBox)
				.Text_Lambda([this]() { return FText::FromString(BwUrlText); })
				.HintText(LOCTEXT("BwAddressHint", "https://benchweb.example.org"))
				.OnTextChanged_Lambda([this](const FText& T) { BwUrlText = T.ToString(); })
				.OnTextCommitted_Lambda([this](const FText& T, ETextCommit::Type C) { BwUrlText = T.ToString(); if (C == ETextCommit::OnEnter) StartSignIn(); })
				.Font(BenchUi::Font(10))
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				BenchUi::Button(LOCTEXT("BwGo", "Sign in with GitHub"), BenchUi::GoBtn, [this]() { StartSignIn(); },
					TAttribute<bool>::CreateLambda([this]() { return !BwUrlText.TrimStartAndEnd().IsEmpty(); }))
			]
		];
	}
	if (!BwError.IsEmpty())
	{
		Card->AddSlot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(STextBlock).Text(FText::FromString(BwError)).Font(BenchUi::Font(10)).ColorAndOpacity(BenchUi::Bad).AutoWrapText(true)
		];
	}
	BwBox->AddSlot().AutoHeight().Padding(0, 8, 0, 0)
	[
		SNew(SBorder).BorderImage(BenchUi::White()).BorderBackgroundColor(BenchUi::Card).Padding(FMargin(12.f, 8.f)) [ Card ]
	];
}

void SFSDSBenchPage::Cancel(const FString& Id)
{
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Post(FString::Printf(TEXT("/api/bench/cancel/%s"), *FFSDSMissionControlClient::EncodeSegment(Id)),
		MakeShared<FJsonObject>(), [Weak, Id](const FFSDSMcReply& R)
		{
			TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
			if (!Self.IsValid()) return;
			if (!R.Ok()) Self->SetNote(Self->Unreachable(FString::Printf(TEXT("Couldn't cancel %s"), *Id), R), true);
			Self->FetchQueue();
		});
}

// ---------------------------------------------------------------------------
// The worker

FString SFSDSBenchPage::RepoDir()
{
	return FFSDSStackStarter::FindComposeDir();
}

void SFSDSBenchPage::CheckMachine()
{
	const double T = FPlatformTime::Seconds();
	NextMachineCheck = T + 60.0;
	const FString Repo = RepoDir();
	if (Repo.IsEmpty() || T < MachineCheckUntil) return;
	// run_spec.py --rig saves its checks where the backend reads them (results/.bench/rig.json).
	FString Error;
	if (!BenchUi::LaunchInRepo(Repo, TEXT("fsds-rig-"),
		TEXT("exec python3 tools/sim_benchmark/run_spec.py --rig --json > /dev/null 2>> tools/sim_benchmark/results/.bench/rig-check.out"), Error))
	{
		return;
	}
	// nvidia-smi, docker info and the LattePanda's ssh take a few seconds (about 14 s from
	// WSL on Windows, Python's start included); read it back then.
	MachineCheckUntil = T + 12.0;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	for (const float After : { 4.f, 8.f, 13.f, 20.f })
	{
		RegisterActiveTimer(After, FWidgetActiveTimerDelegate::CreateLambda([Weak](double, float)
		{
			if (TSharedPtr<SFSDSBenchPage> Self = Weak.Pin()) Self->FetchRig();
			return EActiveTimerReturnType::Stop;
		}));
	}
}

void SFSDSBenchPage::StartWorker()
{
	const FString Repo = RepoDir();
	if (Repo.IsEmpty())
	{
		SetNote(TEXT("The IFSSIM folder isn't set: START once to set it up."), true);
		return;
	}
	// It runs on the host like the sim (a benchmark needs the host's Docker and paths; on
	// Windows, WSL), and outlives the page: the queue keeps running when you leave it.
	const FString Log = FPaths::Combine(Repo, TEXT("tools/sim_benchmark/results/.bench/worker.out"));
	FString Error;
	if (!BenchUi::LaunchInRepo(Repo, TEXT("fsds-worker-"),
		TEXT("exec python3 tools/sim_benchmark/run_spec.py --work >> tools/sim_benchmark/results/.bench/worker.out 2>&1"), Error))
	{
		SetNote(FString::Printf(TEXT("Couldn't start the worker: %s"), *Error), true);
		return;
	}
	WorkerStartingUntil = FPlatformTime::Seconds() + BenchUi::WorkerStartS;
	SetNote(FString::Printf(TEXT("Starting the worker; its output goes to %s."), *Log), false);
	NextQueue = 0.0;
	UE_LOG(LogTemp, Log, TEXT("FSDS Benchmarks: starting the worker in %s (log %s)"), *Repo, *Log);

	// No heartbeat in time: say where to look.
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	RegisterActiveTimer(BenchUi::WorkerStartS + 1.f, FWidgetActiveTimerDelegate::CreateLambda([Weak, Log](double, float)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (Self.IsValid() && !Self->bWorkerAlive)
		{
			Self->SetNote(FString::Printf(TEXT("The worker didn't start: see %s."), *Log), true);
		}
		return EActiveTimerReturnType::Stop;
	}));
}

void SFSDSBenchPage::StopWorker()
{
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Post(TEXT("/api/bench/worker/stop"), MakeShared<FJsonObject>(), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		if (!R.Ok()) Self->SetNote(Self->Unreachable(TEXT("Couldn't stop the worker"), R), true);
		else Self->bWorkerStopping = true;
		Self->FetchQueue();
	});
}

// ---------------------------------------------------------------------------
// The queue

FString SFSDSBenchPage::JobDir(const FString& Id)
{
	const FString Repo = RepoDir();
	if (Repo.IsEmpty()) return FString();
	const FString Dir = FPaths::Combine(Repo, TEXT("tools/sim_benchmark/results/.bench/queue"), Id);
	return FPaths::DirectoryExists(Dir) ? Dir : FString();
}

void SFSDSBenchPage::RebuildQueue()
{
	if (!QueueList.IsValid()) return;
	QueueList->ClearChildren();
	if (Jobs.Num() == 0)
	{
		QueueList->AddSlot().AutoHeight()
		[
			SNew(STextBlock).Text(LOCTEXT("Empty", "Nothing queued yet.")).Font(BenchUi::Font(10)).ColorAndOpacity(BenchUi::Muted)
		];
		return;
	}
	for (const FJob& J : Jobs)
	{
		TArray<FString> Meta;
		if (!J.Created.IsEmpty()) Meta.Add(BenchUi::When(J.Created));
		if (!J.RequestedBy.IsEmpty()) Meta.Add(J.RequestedBy);
		if (J.Target == TEXT("runner") && !J.Runner.IsEmpty()) Meta.Add(FString::Printf(TEXT("on %s"), *J.Runner));
		TArray<FString> Detail;
		if (J.Total > 0) Detail.Add(FString::Printf(TEXT("%d of %d jobs"), J.Done, J.Total));
		if (!J.Current.IsEmpty() && J.State == TEXT("running")) Detail.Add(J.Current);
		if (!J.Waiting.IsEmpty() && J.State == TEXT("queued")) Detail.Add(FString::Printf(TEXT("waiting: %s"), *J.Waiting));
		const bool bCancellable = J.State == TEXT("queued") || J.State == TEXT("running");
		const FString Dir = JobDir(J.Id);

		QueueList->AddSlot().AutoHeight().Padding(0, 0, 0, 6)
		[
			SNew(SBorder)
			.BorderImage(BenchUi::White())
			.BorderBackgroundColor(BenchUi::Card)
			.Padding(FMargin(10.f, 7.f))
			.ToolTipText(FText::FromString(J.Id))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 8, 0)
					[
						SNew(STextBlock)
						.Text(FText::FromString(J.bCancelRequested && J.State == TEXT("running") ? TEXT("cancelling") : J.State))
						.Font(BenchUi::Font(10, TEXT("Bold"))).ColorAndOpacity(BenchUi::StateColor(J.State))
					]
					+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
					[
						SNew(STextBlock).Text(FText::FromString(J.Name.IsEmpty() ? J.Id : J.Name))
						.Font(BenchUi::Font(11, TEXT("Bold"))).ColorAndOpacity(BenchUi::Ink)
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 0)
				[
					SNew(STextBlock).Text(FText::FromString(FString::Join(Meta, TEXT("  ·  "))))
					.Font(BenchUi::Font(9)).ColorAndOpacity(BenchUi::Muted)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 0)
				[
					SNew(STextBlock).Text(FText::FromString(FString::Join(Detail, TEXT("  ·  "))))
					.Visibility(Detail.Num() ? EVisibility::Visible : EVisibility::Collapsed)
					.Font(BenchUi::Font(9)).ColorAndOpacity(BenchUi::Ink).AutoWrapText(true)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 0)
				[
					SNew(STextBlock).Text(FText::FromString(J.KeepError.IsEmpty() ? FString() : J.bKeepRetries
						? FString::Printf(TEXT("Not uploaded yet: %s. It is tried again when the benchweb can be reached."), *J.KeepError)
						: FString::Printf(TEXT("The upload failed: %s"), *J.KeepError)))
					.Visibility(J.KeepError.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible)
					.Font(BenchUi::Font(9)).ColorAndOpacity(BenchUi::Bad).AutoWrapText(true)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 0)
				[
					// Foxglove's relay for this job: where to connect, the last thing it said, or why it failed
					SNew(STextBlock).Text(FText::FromString(
						J.FoxState == TEXT("error") ? FString::Printf(TEXT("Foxglove: %s"), *J.FoxError)
						: J.FoxState == TEXT("ready") ? FString::Printf(TEXT("Foxglove: connect to %s (Foxglove WebSocket)%s"), *J.FoxUrl,
							J.FoxLast.IsEmpty() ? TEXT("") : *FString::Printf(TEXT("  ·  %s"), *J.FoxLast))
						: J.FoxState == TEXT("starting") ? FString(TEXT("Foxglove: starting...")) : FString()))
					.Visibility(J.FoxState.IsEmpty() || J.FoxState == TEXT("ended") ? EVisibility::Collapsed : EVisibility::Visible)
					.Font(BenchUi::Font(9)).ColorAndOpacity(J.FoxState == TEXT("error") ? BenchUi::Bad : BenchUi::Ink).AutoWrapText(true)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 0)
				[
					SNew(STextBlock).Text(FText::FromString(J.Error))
					.Visibility(J.Error.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible)
					.Font(BenchUi::Font(9)).ColorAndOpacity(BenchUi::Bad).AutoWrapText(true)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 5, 0, 0)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
					[
						SNew(SBox).Visibility(Dir.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible)
						[
							// worker.log and each job's folder
							BenchUi::Button(LOCTEXT("Folder", "Folder"), BenchUi::PlainBtn, [Dir]() { FPlatformProcess::ExploreFolder(*Dir); })
						]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
					[
						SNew(SBox).Visibility(J.Url.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible)
						[
							BenchUi::Button(LOCTEXT("OpenBenchweb", "Open in benchweb"), BenchUi::PlainBtn, [Url = J.Url]() { FPlatformProcess::LaunchURL(*Url, nullptr, nullptr); })
						]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
					[
						SNew(SBox).Visibility(J.Target == TEXT("local") && J.Url.IsEmpty() && bBwSignedIn && (J.State == TEXT("done") || J.State == TEXT("failed")) ? EVisibility::Visible : EVisibility::Collapsed)
						[
							BenchUi::Button(J.bKeepUploading ? LOCTEXT("Keeping", "Uploading...") : LOCTEXT("KeepIt", "Upload to benchweb"), BenchUi::PlainBtn,
								[this, Id = J.Id]() { KeepInBenchweb(Id); }, !J.bKeepUploading)
						]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
					[
						// Foxglove on the running job: the backend serves ws://localhost:8767 through the benchweb's relay
						// (the sim's own bridge keeps 8765). One job at a time; the relay ends with the job.
						SNew(SBox).Visibility(J.State == TEXT("running") && J.Target == TEXT("runner") ? EVisibility::Visible : EVisibility::Collapsed)
						.ToolTipText(LOCTEXT("FoxgloveTip", "Watch this job live in Foxglove: then open a Foxglove WebSocket connection to ws://localhost:8767."))
						[
							J.FoxState == TEXT("ready") || J.FoxState == TEXT("starting")
								? BenchUi::Button(LOCTEXT("FoxgloveStop", "Stop Foxglove"), BenchUi::PlainBtn, [this]() { StopFoxglove(); })
								: BenchUi::Button(LOCTEXT("Foxglove", "Foxglove"), BenchUi::PlainBtn, [this, Id = J.Id]() { StartFoxglove(Id); })
						]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
					[
						SNew(SBox).Visibility(J.State == TEXT("running") && J.FoxState == TEXT("ready") ? EVisibility::Visible : EVisibility::Collapsed)
						[
							BenchUi::Button(LOCTEXT("FoxgloveCopy", "Copy address"), BenchUi::PlainBtn, [Url = J.FoxUrl]() { FPlatformApplicationMisc::ClipboardCopy(*Url); })
						]
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SBox).Visibility(bCancellable && !J.bCancelRequested ? EVisibility::Visible : EVisibility::Collapsed)
						[
							// A running spec stops mid-benchmark: a second click within 4 s.
							BenchUi::Button(TAttribute<FText>::CreateLambda([this, Id = J.Id]()
								{
									return FPlatformTime::Seconds() < CancelArmedUntil && CancelArmedFor == Id
										? LOCTEXT("CancelSure", "Click again to cancel") : LOCTEXT("Cancel", "Cancel");
								}),
								BenchUi::PlainBtn, [this, Id = J.Id]()
								{
									if (FPlatformTime::Seconds() >= CancelArmedUntil || CancelArmedFor != Id)
									{
										CancelArmedFor = Id;
										CancelArmedUntil = FPlatformTime::Seconds() + 4.0;
										return;
									}
									CancelArmedUntil = 0.0;
									Cancel(Id);
								})
						]
					]
				]
			]
		];
	}
}

#undef LOCTEXT_NAMESPACE
