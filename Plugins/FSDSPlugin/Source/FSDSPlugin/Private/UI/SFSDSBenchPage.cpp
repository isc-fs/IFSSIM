#include "UI/SFSDSBenchPage.h"
#include "UI/FSDSTheme.h"

#include "UI/FSDSMissionControlClient.h"
#include "UI/FSDSStackStarter.h"
#include "UI/FSDSWidgets.h"
#include "UI/SFSDSParamsBox.h"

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

	constexpr double QueueEveryS = 3.0;
	constexpr double RigEveryS = 15.0;     // the worker checks the rig once a minute
	constexpr double CheckAfterS = 0.5;    // after the last edit
	constexpr double WorkerStartS = 20.0;  // for its first heartbeat
	constexpr float LabelW = 150.f;
	constexpr float SideW = 330.f;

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
		return FSDSUi::Button(Label, Color == GoBtn ? FSDSUi::EKind::Go : FSDSUi::EKind::Plain, MoveTemp(OnClick), Enabled);
	}

	TSharedRef<SWidget> Choice(TAttribute<FText> Label, TFunction<bool()> IsOn, TFunction<void()> OnPick,
		const FText& Tip = FText::GetEmpty(), TAttribute<bool> Enabled = true, int32 Size = 10)
	{
		return FSDSUi::Choice(Label, MoveTemp(IsOn), MoveTemp(OnPick), Tip, Enabled, Size);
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
		// the worker's path to its bags folder says nothing here
		const int32 Bags = E.Find(TEXT("choose bags from "));
		if (Bags != INDEX_NONE) return E.Left(Bags) + TEXT("no recorded bags to choose from");
		int32 Colon = INDEX_NONE;
		// not a parameter's own name: "v_max: a value is empty." keeps it as the list shows it
		if (E.FindChar(TEXT(':'), Colon) && Colon > 0 && !E.EndsWith(TEXT("a value is empty.")))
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

	FString Span(double Seconds)
	{
		const int32 Min = FMath::Max(1, FMath::RoundToInt(Seconds / 60.0));
		return Min < 60 ? FString::Printf(TEXT("%d min"), Min) : FString::Printf(TEXT("%d h %02d min"), Min / 60, Min % 60);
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
	 *  text, so the backend's check says what's wrong with it. Empty: unset. */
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
		// Git for Windows checks out CRLF; WSL's git, told nothing, calls every such file changed and
		// records the run as uncommitted code. input rather than true: what WSL checks out stays LF.
		const FString Body = TEXT("cd ../../../.. || exit 1\n")
			TEXT("export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=core.autocrlf GIT_CONFIG_VALUE_0=input\n") + Command + TEXT("\n");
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

// ---------------------------------------------------------------------------
// The page

namespace BenchUi
{
	/** The menu is rebuilt every time it opens: what outlives the page (one menu per process). */
	struct FKept
	{
		TMap<FString, FString> CartCode;
		int32 OpenItem = INDEX_NONE;
	};
	FKept Kept;
}

TArray<SFSDSBenchPage::FCartItem> SFSDSBenchPage::KeptCart;

SFSDSBenchPage::~SFSDSBenchPage()
{
	SaveOpen();
	BenchUi::Kept.CartCode = CartCode;
	BenchUi::Kept.OpenItem = OpenItem;
	KeptCart = MoveTemp(Cart);
}

void SFSDSBenchPage::Construct(const FArguments& InArgs)
{
	IsActive = InArgs._IsActive;
	Client = InArgs._Client;
	OnDrivePage = InArgs._OnDrivePage;
	OnLaunched = InArgs._OnLaunched;
	OnQueued = InArgs._OnQueued;
	Draft = MakeShared<FJsonObject>();
	Cart = MoveTemp(KeptCart);
	KeptCart.Reset();
	CartCode = BenchUi::Kept.CartCode;

	SAssignNew(ParamsBox, SFSDSParamsBox).Client(Client);
	ParamsBox->Spec = [this]() { return Cart.IsValidIndex(OpenItem) ? Draft : nullptr; };
	ParamsBox->CodeRef = [this]() { return CodeRef(TEXT("pipeline")); };
	ParamsBox->Others = [this]()
	{
		SFSDSParamsBox::FSpecs Out;
		for (int32 i = 0; i < Cart.Num(); ++i) if (i != OpenItem && Cart[i].Draft.IsValid()) Out.Add(Cart[i].Draft);
		return Out;
	};
	ParamsBox->OnChanged = [this]() { Edited(); };

	ChildSlot
	[
		SNew(SWidgetSwitcher)
		.WidgetIndex_Lambda([this]() { return Tab; })
		+ SWidgetSwitcher::Slot()
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8) [ FSDSUi::Title(LOCTEXT("Title", "Launch")) ]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 10) [ FSDSUi::Muted(LOCTEXT("TestsAbout",
				"Pick tests and run them on this PC or a runner. Results are kept. To just drive, use Drive.")) ]
			+ SVerticalBox::Slot().FillHeight(1.f)
			[
				SNew(SHorizontalBox)
				// ---- the tests, then the open one's settings ----------------------
				+ SHorizontalBox::Slot().FillWidth(1.f)
				[
					SNew(SScrollBox)
					+ SScrollBox::Slot() [ SAssignNew(CardBox, SVerticalBox) ]
					+ SScrollBox::Slot().Padding(0, 6, 8, 0)
					[
						SNew(SBox)
						.Visibility_Lambda([this]() { return Cart.IsValidIndex(OpenItem) ? EVisibility::Visible : EVisibility::Collapsed; })
						[
							FSDSUi::Box(SNew(SVerticalBox)
								+ SVerticalBox::Slot().AutoHeight()
								[
									FSDSUi::Text(TAttribute<FText>::CreateLambda([this]()
										{
											return Cart.IsValidIndex(OpenItem) ? FText::FromString(Cart[OpenItem].Title) : FText::GetEmpty();
										}), 13, FSlateColor(FLinearColor::White), TEXT("Title"))
								]
								+ SVerticalBox::Slot().AutoHeight() [ SAssignNew(FormBox, SVerticalBox) ])
						]
					]
				]
				// ---- the cart, and what is true of all of it -----------------------
				+ SHorizontalBox::Slot().AutoWidth().Padding(16, 0, 0, 0)
				[
					SNew(SBox).WidthOverride(BenchUi::SideW)
					[
						FSDSUi::Box(SNew(SScrollBox)
							+ SScrollBox::Slot() [ FSDSUi::Text(LOCTEXT("Cart", "Cart"), 14, FSlateColor(FLinearColor::White), TEXT("Title")) ]
							+ SScrollBox::Slot() [ SAssignNew(CartBox, SVerticalBox) ]
							+ SScrollBox::Slot().Padding(0, 14, 0, 4) [ FSDSUi::Text(LOCTEXT("WholeCart", "For the whole cart"), 11, FSlateColor(FLinearColor::White), TEXT("Title")) ]
							+ SScrollBox::Slot() [ FSDSUi::Muted(LOCTEXT("PipelineRef", "Pipeline")) ]
							+ SScrollBox::Slot()
							[
								SNew(SEditableTextBox)
								.Font(BenchUi::Font(10))
								.HintText(LOCTEXT("ThisCheckout", "this checkout"))
								.ToolTipText(LOCTEXT("PipelineRefTip", "A branch, #PR or commit of the pipeline. Empty: the code on this PC."))
								.Text_Lambda([this]() { return FText::FromString(CodeRef(TEXT("pipeline"))); })
								.OnTextCommitted_Lambda([this](const FText& T, ETextCommit::Type) { SetCodeRef(TEXT("pipeline"), T.ToString().TrimStartAndEnd()); })
							]
							+ SScrollBox::Slot().Padding(0, 8, 0, 4) [ FSDSUi::Muted(LOCTEXT("Where", "Runner")) ]
							+ SScrollBox::Slot() [ SAssignNew(TargetBox, SVerticalBox) ]
							+ SScrollBox::Slot() [ SAssignNew(BwBox, SVerticalBox) ]
							+ SScrollBox::Slot().Padding(0, 10, 0, 4)
							[
								FSDSUi::Text(TAttribute<FText>::CreateLambda([this]() { return MachineText(); }), 10,
									TAttribute<FSlateColor>::CreateLambda([this]()
									{
										return FSlateColor(NeverHere().IsEmpty() && !HasNotReady() ? FSDSTheme::Good : FSDSTheme::Warn);
									}))
							]
							+ SScrollBox::Slot().HAlign(HAlign_Left)
							[
								FSDSUi::Button(LOCTEXT("Setup", "Setup"), FSDSUi::EKind::Plain, [this]() { Tab = 1; RebuildSetup(); })
							]
							+ SScrollBox::Slot().Padding(0, 10, 0, 0)
							[
								FSDSUi::Muted(LOCTEXT("NotComparedHere", "Runs on this PC aren't compared here. Uploaded ones can be, on the benchweb."), 9)
							])
					]
				]
			]
			// ---- what will happen, and Launch ----------------------------------
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 10, 0, 0)
			[
				SNew(SBorder).BorderImage(BenchUi::White()).BorderBackgroundColor(FSDSTheme::Gold).Padding(FMargin(0, 3, 0, 0))
				[
					SNew(SBorder).BorderImage(BenchUi::White()).BorderBackgroundColor(FSDSTheme::Card).Padding(FMargin(14.f, 8.f))
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight()
							[
								FSDSUi::Text(TAttribute<FText>::CreateLambda([this]() { return SumText(); }), 13, FSlateColor(FLinearColor::White), TEXT("Bold"))
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								FSDSUi::Text(TAttribute<FText>::CreateLambda([this]() { return DetailText(); }), 10,
									TAttribute<FSlateColor>::CreateLambda([this]()
									{
										return FSlateColor(Cart.Num() == 0 || (bCheckOk && NeverHere().IsEmpty()
											&& !Cart.ContainsByPredicate([](const FCartItem& I) { return I.bCheckDone && !I.bCheckOk; })) ? FSDSTheme::Muted : FSDSTheme::Bad);
									}))
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(STextBlock)
								.Text_Lambda([this]() { return FText::FromString(Note); })
								.Visibility_Lambda([this]() { return Note.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
								.ColorAndOpacity_Lambda([this]() { return FSlateColor(bNoteError ? BenchUi::Bad : BenchUi::Accent); })
								.Font(BenchUi::Font(10, TEXT("Bold"))).AutoWrapText(true)
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12, 0, 0, 0)
						[
							SNew(SBox).WidthOverride(200.f)
							.Visibility_Lambda([this]() { return bNamingPreset ? EVisibility::Visible : EVisibility::Collapsed; })
							[
								SAssignNew(PresetName, SEditableTextBox).HintText(LOCTEXT("PresetName", "Name of the preset"))
								.OnTextCommitted_Lambda([this](const FText&, ETextCommit::Type How) { if (How == ETextCommit::OnEnter) SavePreset(); })
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8, 0, 0, 0)
						[
							FSDSUi::Button(TAttribute<FText>::CreateLambda([this]()
								{
									return bNamingPreset ? LOCTEXT("SaveNamed", "Save") : LOCTEXT("SavePreset", "Save cart as preset");
								}),
								FSDSUi::EKind::Plain, [this]() { SavePreset(); },
								TAttribute<bool>::CreateLambda([this]() { return Cart.Num() > 0 && bBwSignedIn; }), 11)
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12, 0, 0, 0)
						[
							FSDSUi::Button(TAttribute<FText>::CreateLambda([this]()
								{
									if (bLaunching || bSnapshotting) return LOCTEXT("Launching", "Launching...");
									return Cart.Num() == 0 ? LOCTEXT("LaunchBtn", "Launch")
										: FText::Format(LOCTEXT("LaunchN", "Launch {0} {0}|plural(one=test,other=tests)"), FText::AsNumber(Cart.Num()));
								}),
								FSDSUi::EKind::Go, [this]() { Launch(); }, TAttribute<bool>::CreateLambda([this]() { return CanQueue(); }), 13)
						]
					]
				]
			]
		]
		// ---- the setup: components and this machine ------------------------------
		+ SWidgetSwitcher::Slot()
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left) [ FSDSUi::LinkButton(LOCTEXT("BackToLaunch", "< Launch"), [this]() { Tab = 0; }, 10, false) ]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f) [ FSDSUi::Title(LOCTEXT("SetupTitle", "Setup")) ]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					FSDSUi::Button(LOCTEXT("Refresh", "Refresh"), FSDSUi::EKind::Plain, [this]()
					{
						FetchPresets();
						FetchManifest();
						ParamsBox->Invalidate();
						FetchRig();
						CheckMachine();
					})
				]
			]
			+ SVerticalBox::Slot().FillHeight(1.f)
			[
				SNew(SScrollBox)
				+ SScrollBox::Slot() [ SAssignNew(SetupBox, SVerticalBox) ]
			]
		]
	];

	RebuildCards();
	RebuildCart();
	if (Cart.IsValidIndex(BenchUi::Kept.OpenItem)) ShowItem(BenchUi::Kept.OpenItem);
	RebuildForm();
	RebuildTarget();
	RegisterActiveTimer(0.25f, FWidgetActiveTimerDelegate::CreateSP(this, &SFSDSBenchPage::Poll));
}

bool SFSDSBenchPage::HasNotReady() const
{
	for (const FString& P : Needs()) if (BoxState(P) == EBox::NotNow || BoxState(P) == EBox::Never) return true;
	return false;
}

FText SFSDSBenchPage::MachineText() const
{
	const FRunner* R = CurrentRunner();
	const FString Where = bRunner && R ? R->Name : FString(TEXT("This PC"));
	const FString Never = NeverHere();
	if (!Never.IsEmpty()) return FText::FromString(FString::Printf(TEXT("%s can't run %s."), *Where, *Never));
	for (const FString& P : Needs())
	{
		FString Why;
		const EBox B = BoxState(P, &Why);
		if (B == EBox::NotNow) return FText::FromString(FString::Printf(TEXT("%s can't now: %s."), *Where, *Why));
	}
	if (!bRunner && !bRigKnown) return LOCTEXT("MachineUnknown", "This PC hasn't been checked yet.");
	return FText::FromString(FString::Printf(TEXT("%s is ready."), *Where));
}

FText SFSDSBenchPage::SumText() const
{
	if (Cart.Num() == 0) return LOCTEXT("EmptyCart", "The cart is empty: add a test.");
	FString Out = FText::Format(LOCTEXT("InCart", "{0} {0}|plural(one=test,other=tests) in the cart"), FText::AsNumber(Cart.Num())).ToString();
	if (!bRunner || !bBwSignedIn) return FText::FromString(Out);
	double Total = 0.0;
	bool bAtLeast = false;
	for (const FCartItem& I : Cart)
	{
		if (I.Seconds < 0.0) bAtLeast = true;
		else { Total += I.Seconds; bAtLeast |= I.bAtLeast; }
	}
	if (Total <= 0.0) return FText::FromString(Out + TEXT("  ·  no estimate yet"));
	Out += (bAtLeast ? TEXT("  ·  takes at least ") : TEXT("  ·  takes about ")) + BenchUi::Span(Total);
	FDateTime Start;
	if (FDateTime::ParseIso8601(*Cart[0].Starts, Start))
	{
		const FDateTime Done = FMath::Max(Start, FDateTime::UtcNow()) + FTimespan::FromSeconds(Total);
		Out += TEXT("  ·  done around ") + BenchUi::When(Done.ToIso8601()) + (bAtLeast ? TEXT(" or later") : TEXT(""));
	}
	return FText::FromString(Out);
}

FText SFSDSBenchPage::DetailText() const
{
	TArray<FString> Out;
	if (Cart.IsValidIndex(OpenItem) && bChecked && CheckDueAt <= 0.0 && !bCheckOk)
	{
		for (const FString& E : CheckErrors) Out.Add(Cart[OpenItem].Title + TEXT(": ") + BenchUi::Pretty(E));
	}
	for (int32 i = 0; i < Cart.Num(); ++i)
	{
		if (i == OpenItem || !Cart[i].bCheckDone || Cart[i].bCheckOk) continue;
		for (const FString& E : Cart[i].Errors) Out.Add(Cart[i].Title + TEXT(": ") + BenchUi::Pretty(E));
	}
	if (!NeverHere().IsEmpty()) Out.Add(MachineText().ToString());
	if (Out.Num() == 0)
	{
		if (Cart.IsValidIndex(OpenItem) && bCheckOk && CheckLines.Num() > 0)
		{
			Out.Add(Cart[OpenItem].Title + TEXT(": ") + FString::Join(CheckLines, TEXT("  ·  ")) + (bRunner && !Estimate.IsEmpty() ? TEXT(", ") + Estimate : FString()));
		}
		Out.Add(TEXT("Run one by one. The menu closes while a job drives; Esc brings it back."));
	}
	return FText::FromString(FString::Join(Out, TEXT("\n")));
}

// ---------------------------------------------------------------------------
// The cards

void SFSDSBenchPage::RebuildCards()
{
	if (!CardBox.IsValid()) return;
	CardBox->ClearChildren();
	auto Card = [](const FString& Title, const FString& Sub, TFunction<void()> OnClick, bool bEnabled = true) -> TSharedRef<SWidget>
	{
		return SNew(SButton)
			.IsFocusable(false)
			.IsEnabled(bEnabled)
			.ButtonStyle(&FSDSTheme::FlatButton())
			.ButtonColorAndOpacity(FSDSTheme::Line)
			.ContentPadding(FMargin(0.f))
			.OnClicked_Lambda([OnClick]() { OnClick(); return FReply::Handled(); })
			[
				SNew(SBox).MinDesiredWidth(150.f).Padding(1.f)
				[
					SNew(SBorder).BorderImage(BenchUi::White()).BorderBackgroundColor(FSDSTheme::Card).Padding(FMargin(12.f, 8.f))
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(STextBlock).Text(FText::FromString(TEXT("+ ") + Title)).Font(BenchUi::Font(11, TEXT("Bold"))).ColorAndOpacity(FLinearColor::White)
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(STextBlock).Text(FText::FromString(Sub)).Font(BenchUi::Font(9)).ColorAndOpacity(BenchUi::Muted)
						]
					]
				]
			];
	};
	auto Group = [this](const FText& Title) -> TSharedRef<SWrapBox>
	{
		CardBox->AddSlot().AutoHeight().Padding(0, 6, 0, 4) [ FSDSUi::Label(Title) ];
		const TSharedRef<SWrapBox> W = BenchUi::Wrap();
		CardBox->AddSlot().AutoHeight().Padding(0, 0, 8, 6) [ W ];
		return W;
	};
	const TSharedRef<SWrapBox> InSim = Group(LOCTEXT("GDrive", "DRIVE IN THE SIM"));
	const TSharedRef<SWrapBox> Replay = Group(LOCTEXT("GReplay", "REPLAY A RECORDING"));
	for (const FCard& C : Cards)
	{
		const bool bLacks = LacksBags(C.Spec);
		(C.Group == TEXT("replay") ? Replay : InSim)->AddSlot()
		[
			Card(C.Title, bLacks ? FString(TEXT("no recorded bags")) : C.Sub,
				[this, C]() { AddToCart(C.Title, C.Check, C.Spec, false); }, !bLacks)
		];
	}
	const TSharedRef<SWrapBox> Saved = Group(LOCTEXT("GBundles", "BUNDLES AND SAVED PRESETS"));
	TArray<FBundle> All = Bundles;
	All.Append(Own);
	for (const FBundle& B : All)
	{
		Saved->AddSlot()
		[
			Card(B.Title, B.Sub, [this, B]()
			{
				TArray<FString> Out;
				for (const FBundleItem& I : B.Items)
				{
					if (LacksBags(I.Spec)) Out.Add(I.Title);
					else AddToCart(I.Title, I.Check, I.Spec, B.bOwn);
				}
				if (Out.Num()) SetNote(TEXT("Left out, no recorded bags: ") + FString::Join(Out, TEXT(", ")), false);
			})
		];
	}
	if (!PresetsNote.IsEmpty()) CardBox->AddSlot().AutoHeight() [ FSDSUi::Text(FText::FromString(PresetsNote), 10, FSlateColor(FSDSTheme::Bad)) ];
}

bool SFSDSBenchPage::LacksBags(const TSharedPtr<FJsonObject>& Spec) const
{
	const TSharedPtr<FJsonObject>* All = nullptr;
	if (!bManifestKnown || !Spec.IsValid() || !Spec->TryGetObjectField(TEXT("benchmarks"), All)) return false;
	for (const FBench& B : Benches)
	{
		const TSharedPtr<FJsonObject>* O = nullptr;
		if (B.Bags.IsEmpty() || !(*All)->TryGetObjectField(B.Name, O) || (*O)->HasField(TEXT("bags"))) continue;
		const TArray<FString>* Have = BagsByKind.Find(B.Bags);
		if (!Have || Have->Num() == 0) return true;
	}
	return false;
}

// ---------------------------------------------------------------------------
// The cart

void SFSDSBenchPage::SaveOpen()
{
	if (!Cart.IsValidIndex(OpenItem)) return;
	FCartItem& I = Cart[OpenItem];
	I.Draft = Draft;
	I.DraftName = DraftName;
	I.AutoName = AutoName;
	I.bNameTouched = bNameTouched;
	I.bEdited = bEdited;
	I.Overrides = ChosenOverrides;
}

void SFSDSBenchPage::ShowItem(int32 Index)
{
	SaveOpen();
	OpenItem = Cart.IsValidIndex(Index) ? Index : INDEX_NONE;
	const FCartItem Empty;
	const FCartItem& I = OpenItem == INDEX_NONE ? Empty : Cart[OpenItem];
	Draft = I.Draft.IsValid() ? I.Draft : MakeShared<FJsonObject>();
	DraftName = I.DraftName;
	AutoName = I.AutoName;
	bNameTouched = I.bNameTouched;
	bEdited = I.bEdited;
	ChosenOverrides = I.Overrides;
	Current = FPreset();
	Current.Name = I.Check;
	Current.Title = I.Title;
	Current.Spec = I.Base;
	Current.bOwn = I.bOwn;
	Estimate.Reset();
	bTracksOpen = false;
	bChecked = bCheckOk = false;
	CheckErrors.Reset();
	CheckLines.Reset();
	++CheckSerial;   // a reply about the item before this one is no longer wanted
	CheckDueAt = OpenItem == INDEX_NONE ? 0.0 : FPlatformTime::Seconds();
	FillBags();
	RebuildForm();
	RebuildCart();
}

void SFSDSBenchPage::AddToCart(const FString& Title, const FString& Check, const TSharedPtr<FJsonObject>& Spec, bool bOwn)
{
	if (bLaunching || bSnapshotting || !Spec.IsValid()) return;
	FCartItem I;
	I.Title = Title;
	I.Check = Check;
	I.bOwn = bOwn;
	I.Base = Spec;
	I.Draft = BenchUi::Copy(Spec);
	I.Draft->RemoveField(TEXT("name"));   // SpecName() names it
	SetNote(FString(), false);
	Cart.Add(MoveTemp(I));
	ShowItem(Cart.Num() - 1);
	FetchName();
}

void SFSDSBenchPage::AddSpec(const TSharedPtr<FJsonObject>& Spec, const FString& Title)
{
	if (!Spec.IsValid()) return;
	const TSharedPtr<FJsonObject> S = BenchUi::Copy(Spec);
	const TSharedPtr<FJsonObject>* B = nullptr;
	const TSharedPtr<FJsonObject>* M = nullptr;
	const TSharedPtr<FJsonObject>* Set = nullptr;
	// the address the backend filled in when it was queued
	if (S->TryGetObjectField(TEXT("benchmarks"), B) && (*B)->TryGetObjectField(TEXT("missions"), M)
		&& (*M)->TryGetObjectField(TEXT("settings"), Set)) (*Set)->RemoveField(TEXT("mc_url"));
	Tab = 0;
	AddToCart(Title, FString(), S, false);
}

TArray<TSharedPtr<FJsonObject>> SFSDSBenchPage::CartSpecs()
{
	SaveOpen();
	TArray<TSharedPtr<FJsonObject>> Out;
	for (const FCartItem& Item : Cart)
	{
		if (Item.Draft.IsValid()) Out.Add(BuildSpec(Item.Draft, Item.Overrides, Item.Title));
	}
	return Out;
}

void SFSDSBenchPage::FetchCartEstimates()
{
	if (!Client.IsValid() || !bRunner || !bBwSignedIn) return;
	for (int32 i = 0; i < Cart.Num(); ++i)
	{
		FCartItem& Item = Cart[i];
		const TSharedPtr<FJsonObject> From = i == OpenItem ? Draft : Item.Draft;
		if (!From.IsValid()) continue;
		const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
		Body->SetObjectField(TEXT("spec"), i == OpenItem ? BuildSpec() : BuildSpec(From, Item.Overrides, Item.Title));
		Body->SetNumberField(TEXT("runner"), RunnerId);
		if (!Item.Check.IsEmpty()) Body->SetStringField(TEXT("check"), Item.Check);
		const FString Key = BenchUi::ToJson(Body);
		if (Key == Item.EstimateKey) continue;
		Item.EstimateKey = Key;
		Item.Seconds = -1.0;
		TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
		Client->Post(TEXT("/api/bench/benchweb/estimate"), Body, [Weak, Key](const FFSDSMcReply& R)
		{
			TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
			const TSharedPtr<FJsonObject> O = R.Object();
			if (!Self.IsValid() || !R.Ok() || !O.IsValid()) return;
			for (FCartItem& It : Self->Cart)
			{
				if (It.EstimateKey != Key) continue;
				double Secs = 0.0;
				const bool bAll = O->TryGetNumberField(TEXT("expected_s"), Secs);
				if ((bAll || O->TryGetNumberField(TEXT("at_least_s"), Secs)) && Secs >= 1.0)
				{
					It.Seconds = Secs;
					It.bAtLeast = !bAll;
					O->TryGetStringField(TEXT("starts"), It.Starts);
				}
			}
		});
	}
}

void SFSDSBenchPage::SavePreset()
{
	const FString Name = PresetName.IsValid() ? PresetName->GetText().ToString().TrimStartAndEnd() : FString();
	if (!bNamingPreset || Name.IsEmpty())
	{
		bNamingPreset = true;
		if (PresetName.IsValid()) FSlateApplication::Get().SetKeyboardFocus(PresetName);
		return;
	}
	const TArray<TSharedPtr<FJsonObject>> Specs = CartSpecs();
	if (!Client.IsValid() || Specs.Num() == 0) return;
	TSharedPtr<FJsonObject> Spec = Specs[0];
	if (Specs.Num() > 1)
	{
		TArray<TSharedPtr<FJsonValue>> Items;
		for (const TSharedPtr<FJsonObject>& S : Specs)
		{
			const TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
			Item->SetStringField(TEXT("type"), TEXT("benchmark"));
			Item->SetObjectField(TEXT("spec"), S);
			Items.Add(MakeShared<FJsonValueObject>(Item));
		}
		Spec = MakeShared<FJsonObject>();
		Spec->SetArrayField(TEXT("items"), Items);
	}
	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetStringField(TEXT("name"), Name.Left(60));
	Body->SetObjectField(TEXT("spec"), Spec);
	bNamingPreset = false;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Post(TEXT("/api/bench/benchweb/presets"), Body, [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		Self->SetNote(R.Ok() ? TEXT("Saved. Share it from Presets.") : TEXT("The benchweb didn't save the preset."), !R.Ok());
		if (R.Ok())
		{
			Self->PresetName->SetText(FText::GetEmpty());
			Self->FetchOwnPresets();
		}
	});
}

void SFSDSBenchPage::RemoveItem(int32 Index)
{
	if (!Cart.IsValidIndex(Index)) return;
	SaveOpen();
	const int32 Open = OpenItem == Index ? FMath::Min(Index, Cart.Num() - 2) : OpenItem > Index ? OpenItem - 1 : OpenItem;
	Cart.RemoveAt(Index);
	OpenItem = INDEX_NONE;   // nothing to save back
	ShowItem(Open);
}

void SFSDSBenchPage::RebuildCart()
{
	if (!CartBox.IsValid()) return;
	CartBox->ClearChildren();
	if (Cart.Num() == 0)
	{
		CartBox->AddSlot().AutoHeight().Padding(0, 4) [ FSDSUi::Muted(LOCTEXT("CartHint", "Click a test to add it.")) ];
		return;
	}
	for (int32 i = 0; i < Cart.Num(); ++i)
	{
		TSharedRef<SVerticalBox> Item = SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f)
				[
					FSDSUi::LinkButton(FText::FromString((i == OpenItem ? TEXT("> ") : TEXT("")) + Cart[i].Title), [this, i]() { ShowItem(i); }, 11)
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					FSDSUi::LinkButton(LOCTEXT("Remove", "Remove"), [this, i]() { if (!bLaunching && !bSnapshotting) RemoveItem(i); }, 9)
				]
			];
		Item->AddSlot().AutoHeight()
		[
			FSDSUi::Text(TAttribute<FText>::CreateLambda([this, i]()
			{
				return bRunner && Cart.IsValidIndex(i) && Cart[i].Seconds >= 0.0
					? FText::FromString((Cart[i].bAtLeast ? TEXT("at least ") : TEXT("about ")) + BenchUi::Span(Cart[i].Seconds))
					: FText::GetEmpty();
			}), 9, FSlateColor(FSDSTheme::Muted))
		];
		if (!Cart[i].Error.IsEmpty()) Item->AddSlot().AutoHeight() [ FSDSUi::Text(FText::FromString(Cart[i].Error), 9, FSlateColor(FSDSTheme::Bad)) ];
		CartBox->AddSlot().AutoHeight().Padding(0, 4, 0, 0) [ Item ];
	}
}

FString SFSDSBenchPage::CodeRef(const FString& Repo) const
{
	return CartCode.FindRef(Repo);
}

/** A ref as a card shows it: a pinned commit's 40 characters don't break, so eight of them. */
static FString ShortRef(const FString& Ref)
{
	int32 At = INDEX_NONE;
	return Ref.FindChar(TEXT('@'), At) && Ref.Len() - At - 1 > 12 ? Ref.Left(At + 9) : Ref;
}

void SFSDSBenchPage::SetCodeRef(const FString& Repo, const FString& Ref)
{
	if (CartCode.FindRef(Repo) == Ref) return;
	if (Ref.IsEmpty()) CartCode.Remove(Repo);
	else CartCode.Add(Repo, Ref);
	Edited();
	RebuildSetup();
}

// ---------------------------------------------------------------------------
// Launch

void SFSDSBenchPage::Launch()
{
	if (!CanQueue()) return;
	SetNote(FString(), false);
	for (FCartItem& I : Cart) I.Error.Reset();
	Launched = 0;
	bLaunching = true;
	ShowItem(0);
	if (bRunner) LaunchOnRunner();
	else PostNext(FString());
}

/** Queues the cart's first test, then the rest; a refused one stays, with what comes after it. */
void SFSDSBenchPage::PostNext(const FString& SnapshotIdIn)
{
	if (Cart.Num() == 0)
	{
		bLaunching = false;
		if (!bRunner && !bWorkerAlive)
		{
			FString Error;
			if (!LaunchWorker(Error))
			{
				SetNote(FString::Printf(TEXT("Queued %d, but the worker didn't start: %s"), Launched, *Error), true);
				return;
			}
		}
		bKeepLocal = false;   // "this one": the next run uploads again
		SetNote(FString::Printf(TEXT("Queued %d."), Launched), false);
		OnLaunched.ExecuteIfBound();
		return;
	}
	bLaunching = true;
	ShowItem(0);
	const FString Name = !bNameTouched && AutoName.IsEmpty() ? Cart[0].Title : SpecName();
	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	const TSharedRef<FJsonObject> Spec = BuildSpec();
	if (bRunner)
	{
		if (!bNameTouched) Spec->RemoveField(TEXT("name"));   // the benchweb names it, with its code
		Body->SetStringField(TEXT("target"), TEXT("runner"));
		Body->SetNumberField(TEXT("runner"), RunnerId);
		if (!Current.Name.IsEmpty()) Body->SetStringField(TEXT("check"), Current.Name);
		if (!SnapshotIdIn.IsEmpty()) Body->SetStringField(TEXT("snapshot"), SnapshotIdIn);
		if (bNameTouched) Body->SetStringField(TEXT("name"), Name);
	}
	else
	{
		Spec->SetStringField(TEXT("name"), Name);
		Body->SetStringField(TEXT("target"), TEXT("local"));
		Body->SetBoolField(TEXT("keep"), bBwSignedIn && !bKeepLocal);
		Body->SetStringField(TEXT("name"), Name);
		Body->SetStringField(TEXT("requested_by"), FString::Printf(TEXT("%s@%s"), FPlatformProcess::UserName(), FPlatformProcess::ComputerName()));
	}
	Body->SetObjectField(TEXT("spec"), Spec);
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Post(TEXT("/api/bench/launch"), Body, [Weak, Name, SnapshotIdIn](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		if (!Self.IsValid()) return;
		if (!R.Ok() || !R.Object().IsValid())
		{
			Self->bLaunching = false;
			const FString Why = Self->Unreachable(FString::Printf(TEXT("Couldn't queue %s"), *Name), R);
			if (Self->Cart.IsValidIndex(0)) Self->Cart[0].Error = Why;
			Self->RebuildCart();
			// what did get queued still needs its worker
			FString Error;
			if (Self->Launched > 0 && !Self->bRunner && !Self->bWorkerAlive) LaunchWorker(Error);
			Self->SetNote(FString::Printf(TEXT("%d queued. %s %s"), Self->Launched, *Why, *Error), true);
			return;
		}
		++Self->Launched;
		FString Id;
		if (R.Object()->TryGetStringField(TEXT("id"), Id)) Self->OnQueued.ExecuteIfBound(Id);
		Self->RemoveItem(0);
		Self->PostNext(SnapshotIdIn);
	});
}

// ---------------------------------------------------------------------------
// The worker

bool SFSDSBenchPage::LaunchWorker(FString& Error)
{
	const FString Repo = RepoDir();
	if (Repo.IsEmpty())
	{
		Error = TEXT("The IFSSIM folder isn't set: Drive, Start with Autonomous, sets it up.");
		return false;
	}
	// It runs on the host like the sim (a benchmark needs the host's Docker and paths; on
	// Windows, WSL), and outlives the page. A second one exits at once: one per results folder.
	if (!BenchUi::LaunchInRepo(Repo, TEXT("fsds-worker-"),
		TEXT("exec python3 tools/sim_benchmark/run_spec.py --work >> tools/sim_benchmark/results/.bench/worker.out 2>&1"), Error))
	{
		return false;
	}
	UE_LOG(LogTemp, Log, TEXT("FSDS Launch: starting the worker in %s (log tools/sim_benchmark/results/.bench/worker.out)"), *Repo);
	return true;
}

void SFSDSBenchPage::SignInNow()
{
	if (bBwSigning) { FPlatformProcess::LaunchURL(*BwUri, nullptr, nullptr); return; }
	if (SignInWaitUntil > 0.0) return;
	bBwOpen = true;   // Launch shows the address and any error too
	StartSignIn();
}

void SFSDSBenchPage::OpenSignIn()
{
	Tab = 0;
	bBwOpen = true;
	RebuildTarget();
}

/** Whether a worker is up: Launch starts one when it isn't. */
void SFSDSBenchPage::FetchQueue()
{
	NextQueue = FPlatformTime::Seconds() + BenchUi::QueueEveryS;
	if (!Client.IsValid()) return;
	TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
	Client->Get(TEXT("/api/bench/queue?limit=1"), [Weak](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
		const TSharedPtr<FJsonObject> O = R.Object();
		const TSharedPtr<FJsonObject>* W = nullptr;
		if (!Self.IsValid() || !R.Ok() || !O.IsValid() || !O->TryGetObjectField(TEXT("worker"), W)) return;
		const bool bWas = Self->bWorkerAlive;
		Self->bQueueKnown = true;
		Self->bWorkerAlive = false;
		(*W)->TryGetBoolField(TEXT("alive"), Self->bWorkerAlive);
		if (Self->bWorkerAlive && !bWas) Self->FetchRig();   // its first checks
	}, 15.f);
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
	// a saved preset names its job; a card, as the benchweb's check of its kind
	if (P->bOwn) Body->SetStringField(TEXT("check"), P->Title);
	else if (!P->Name.IsEmpty()) Body->SetStringField(TEXT("check"), P->Name);
	if (P->bOwn && P->Spec.IsValid()) Body->SetObjectField(TEXT("base"), P->Spec);
	else if (P->Name == TEXT("planning-control") && PlanningSpec.IsValid()) Body->SetObjectField(TEXT("base"), PlanningSpec);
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
	if (!P->Name.IsEmpty()) Body->SetStringField(TEXT("check"), P->Name);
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
	return BuildSpec(Draft, ChosenOverrides, SpecName());
}

TSharedRef<FJsonObject> SFSDSBenchPage::BuildSpec(const TSharedPtr<FJsonObject>& From, const TArray<FString>& Picked, const FString& Name) const
{
	const TSharedPtr<FJsonObject> S = BenchUi::Copy(From);
	S->SetStringField(TEXT("name"), Name);
	if (CartCode.Num() > 0)
	{
		const TSharedPtr<FJsonObject>* Have = nullptr;
		const TSharedPtr<FJsonObject> Code2 = S->TryGetObjectField(TEXT("code"), Have) ? *Have : MakeShared<FJsonObject>();
		for (const TPair<FString, FString>& KV : CartCode)
		{
			// a local run uses this sim: a pinned IFSSIM is for a runner, and would only misname the run
			if (bRunner || KV.Key != TEXT("ifssim")) Code2->SetStringField(KV.Key, KV.Value);
		}
		S->SetObjectField(TEXT("code"), Code2);
	}
	if (Picked.Num() > 0)
	{
		const TSharedPtr<FJsonObject>* Have = nullptr;
		const TSharedPtr<FJsonObject> ByHand = S->TryGetObjectField(TEXT("pipeline"), Have) ? *Have : MakeShared<FJsonObject>();
		const TSharedPtr<FJsonObject> Pipeline = MakeShared<FJsonObject>();
		// in the order they were picked: a later file wins, as run_spec.py merges files
		for (const FString& File : Picked)
		{
			const FOverride* O = Overrides.FindByPredicate([&File](const FOverride& X) { return X.Name == File; });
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
		// the test's own changes, and what it sweeps, win over the files
		const TSharedPtr<FJsonObject>* Sweep = nullptr;
		for (const auto& Comp : ByHand->Values)
		{
			const TSharedPtr<FJsonObject>* Mine = nullptr;
			if (!Comp.Value.IsValid() || !Comp.Value->TryGetObject(Mine)) continue;
			const FString Key(*Comp.Key);
			const TSharedPtr<FJsonObject>* Existing = nullptr;
			const TSharedPtr<FJsonObject> Into = Pipeline->TryGetObjectField(Key, Existing) ? *Existing : MakeShared<FJsonObject>();
			for (const auto& P : (*Mine)->Values) Into->SetField(FString(*P.Key), P.Value);
			Pipeline->SetObjectField(Key, Into);
		}
		if (S->TryGetObjectField(TEXT("sweep"), Sweep))
		{
			for (const auto& Swept : (*Sweep)->Values)
			{
				FString Path(*Swept.Key), Comp, Param;
				const TSharedPtr<FJsonObject>* Into = nullptr;
				if (Path.RemoveFromStart(TEXT("pipeline.")) && Path.Split(TEXT("."), &Comp, &Param)
					&& Pipeline->TryGetObjectField(Comp, Into)) (*Into)->RemoveField(Param);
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
		if (Where == BenchUi::OnThisPc) S->RemoveField(BenchUi::PipelineOnSetting);   // unset
		else S->SetStringField(BenchUi::PipelineOnSetting, Where);
	}
	Edited();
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
			"pipeline runs, and whether this machine can run it now. Versions apply to the whole cart; boards and where the pipeline runs, to the test open on Launch."))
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
	FormBox->AddSlot().AutoHeight().Padding(0, 14, 0, 0) [ ParamsBox.ToSharedRef() ];
	FormBox->AddSlot().AutoHeight().Padding(0, 8, 0, 0) [ MakeOverridesRow() ];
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
			const TArray<FString>* Its = MissionTracks.Find(M);
			TArray<FString> Names;
			for (const FString& T : Its ? *Its : TArray<FString>()) Names.Add(T.EndsWith(TEXT(".csv")) ? T.LeftChop(4) : T);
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
	auto SimVersion = [this, Here = VersionOf(TEXT("ifssim"), TEXT("IFSSIM"))]()
	{
		const FString Ref = CodeRef(TEXT("ifssim"));
		if (Ref.IsEmpty() && bRunner) return FString(TEXT("IFSSIM: your working copy, snapshotted when you queue (uncommitted files too)"));
		if (Ref.IsEmpty()) return Here();
		return bRunner ? FString::Printf(TEXT("IFSSIM %s, checked out on the runner"), *ShortRef(Ref))
			: FString::Printf(TEXT("%s (IFSSIM %s is for a runner: a local run uses this sim)"), *Here(), *ShortRef(Ref));
	};
	TSharedRef<SWidget> SimExtra = SNew(SBox)
		.Visibility_Lambda([this]() { return bRunner ? EVisibility::Visible : EVisibility::Collapsed; })
		[
			SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6.f, 6.f))
			+ SWrapBox::Slot()
			[
				BenchUi::Button(LOCTEXT("ChangeSimVersion", "Change version"), BenchUi::PlainBtn, [this, Title = SimCode.Label]()
				{
					OpenPicker(Title, IfssimRepo, CodeRef(TEXT("ifssim")), [this](const FString& Ref) { SetCodeRef(TEXT("ifssim"), Ref); });
				}, TAttribute<bool>::CreateLambda([this]() { return !IfssimRepo.IsEmpty(); }))
			]
			+ SWrapBox::Slot()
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
		SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6.f, 6.f))
		+ SWrapBox::Slot()
		[
			BenchUi::Button(LOCTEXT("ChangeVersion", "Change version"), BenchUi::PlainBtn, [this]()
			{
				OpenPicker(BenchUi::SpecField(TEXT("code.pipeline")).Label, PipelineRepo, CodeRef(TEXT("pipeline")), [this](const FString& Ref) { SetCodeRef(TEXT("pipeline"), Ref); });
			}, TAttribute<bool>::CreateLambda([this]() { return !PipelineRepo.IsEmpty(); }))
		]
		+ SWrapBox::Slot()
		[
			SNew(SBox).Visibility_Lambda([this]() { return CodeRef(TEXT("pipeline")).IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
			[
				BenchUi::Button(LOCTEXT("UseCheckout", "Use this checkout's"), BenchUi::PlainBtn, [this]() { SetCodeRef(TEXT("pipeline"), FString()); })
			]
		]
	];
	auto PipeVersion = [this, Here = VersionOf(TEXT("pipeline"), TEXT("IFS09"))]()
	{
		const FString Ref = CodeRef(TEXT("pipeline"));
		if (Ref.IsEmpty() && bRunner) return FString(TEXT("IFS09: your working copy's pipeline/, snapshotted when you queue"));
		return Ref.IsEmpty() ? Here() : FString::Printf(TEXT("IFS09 %s, fetched when the run starts (not this checkout's pipeline/)"), *ShortRef(Ref));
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
	// words of this row's own: the schema's are the form's, which has no parameter list above it
	return BenchUi::Row(TEXT("Override files"),
		Overrides.Num() == 0 ? TEXT("Files of pipeline parameter changes (YAML, a pipeline: section) go in the overrides folder; Refresh on Setup shows them.")
			: TEXT("Files of pipeline parameter changes; a file picked later wins, and what you change above wins over them."),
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
		// Unset is off, except replace_stack: a runner's agent and the local queue both stop a running stack.
		auto Is = [this, N, Key](bool bWant)
		{
			const TSharedPtr<FJsonObject> O = SettingsObj(N);
			bool V = false;
			if (!O.IsValid() || !O->TryGetBoolField(Key, V)) V = Key == TEXT("replace_stack");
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

void SFSDSBenchPage::OpenPicker(const FString& Title, const FString& Repo, const FString& Now, TFunction<void(const FString&)> OnPick)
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
	PickerBranch = Now;
	PickerCommit.Reset();
	FString Base, Pinned;
	if (Now.Split(TEXT("@"), &Base, &Pinned, ESearchCase::CaseSensitive, ESearchDir::FromEnd)) { PickerBranch = Base; PickerCommit = Pinned; }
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

/** The suggestions without Slate's white box on the matched letters, which hides the light text. */
static const FTextBlockStyle& SuggestionStyle()
{
	static const FTextBlockStyle Style = FTextBlockStyle(FCoreStyle::Get().GetWidgetStyle<FTextBlockStyle>("SuggestionTextBox.Text"))
		.SetHighlightShape(FSlateNoResource());
	return Style;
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
		.SuggestionTextStyle(&SuggestionStyle())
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
		.SuggestionTextStyle(&SuggestionStyle())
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
	// every item in the cart, named: "Release: virtual boards (IFS-vHIL not found)"
	TArray<FString> Out;
	for (int32 i = 0; i < Cart.Num(); ++i)
	{
		TArray<FString> Whys;
		for (const FString& Part : i == OpenItem ? Needs() : Cart[i].Needs)
		{
			FString Why;
			if (BoxState(Part, &Why) == EBox::Never) Whys.Add(Why.IsEmpty() ? Part : Why);
		}
		if (Whys.Num() > 0) Out.Add(Cart[i].Title + TEXT(" (") + FString::Join(Whys, TEXT("; ")) + TEXT(")"));
	}
	return FString::Join(Out, TEXT(", "));
}

bool SFSDSBenchPage::CanQueue() const
{
	if (!Client.IsValid() || bLaunching || bSnapshotting || Cart.Num() == 0 || !NeverHere().IsEmpty()) return false;
	if (bRunner)
	{
		const FRunner* R = CurrentRunner();
		if (!bBwSignedIn || !R || !R->bMayLaunch) return false;
	}
	// Without the manifest the specs go as they are, and the worker checks them.
	if (!bManifestKnown || !ManifestError.IsEmpty() || !Cart.IsValidIndex(OpenItem)) return true;
	for (int32 i = 0; i < Cart.Num(); ++i)
	{
		if (i != OpenItem && !(Cart[i].bCheckDone && Cart[i].bCheckOk)) return false;
	}
	return CheckDueAt <= 0.0 && bChecked && bCheckOk;
}

const SFSDSBenchPage::FPreset* SFSDSBenchPage::Chosen() const
{
	return Cart.IsValidIndex(OpenItem) ? &Current : nullptr;
}

// ---------------------------------------------------------------------------
// The backend

EActiveTimerReturnType SFSDSBenchPage::Poll(double Now, float Dt)
{
	// Hidden in the menu's switcher, this timer doesn't run at all, so it never saw
	// the page go: after a gap it is being shown again, and reads everything anew.
	const double Polled = FPlatformTime::Seconds();
	if (Polled - LastPolled > 1.0) bWasActive = false;
	LastPolled = Polled;
	const bool bActive = IsActive.Get(true);
	const double T = FPlatformTime::Seconds();
	if (bActive && !bWasActive)
	{
		FetchPresets();
		FetchManifest();
		ParamsBox->Invalidate();
		if (bBwSignedIn) FetchOwnPresets();   // saved on the benchweb since
		NextQueue = NextRig = NextMachineCheck = NextBw = NextRunners = 0.0;
		for (FCartItem& I : Cart) I.CheckedKey.Reset();
	}
	bWasActive = bActive;
	if (!bActive)
	{
		return EActiveTimerReturnType::Continue;
	}
	if (T >= NextEstimates)
	{
		NextEstimates = T + 1.0;
		FetchCartEstimates();
	}
	// The worker checks the machine every minute; without one, the page does.
	if (bQueueKnown && !bWorkerAlive && !bRunner && T >= NextMachineCheck) CheckMachine();
	// read while the backend was still starting: again until it answers
	if ((!PresetsNote.IsEmpty() || !ManifestError.IsEmpty()) && T >= NextCards)
	{
		NextCards = T + 5.0;
		FetchPresets();
		FetchManifest();
	}
	if (T >= NextQueue) FetchQueue();
	if (T >= NextBw) FetchBenchweb();
	if (bBwSignedIn && T >= NextRunners) FetchRunners();
	if (SignInWaitUntil > 0.0 && T >= SignInRetryAt) { SignInRetryAt = T + 30.0; StartSignIn(); }
	if (bBwSigning && T >= NextSignInPoll) PollSignIn();
	if (T >= NextRig && !bRunner) FetchRig();
	if (CheckDueAt > 0.0 && T >= CheckDueAt) Check();
	CheckOthers();
	return EActiveTimerReturnType::Continue;
}

FString SFSDSBenchPage::Unreachable(const FString& What, const FFSDSMcReply& R) const
{
	return R.Reached() ? FString::Printf(TEXT("%s: %s"), *What, *R.Error)
		: FString::Printf(TEXT("Mission Control's backend isn't up yet. The sim starts it by itself, which needs %s and the team's code."),
			FFSDSStackStarter::DockerApp());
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
		if (!R.Ok() || !O.IsValid() || !O->TryGetArrayField(TEXT("cards"), List))
		{
			Page->PresetsNote = R.Ok() ? FString(TEXT("This backend is older than the sim: Settings, Rebuild pipeline, to update it."))
				: Page->Unreachable(TEXT("Couldn't read the tests"), R);
			return;
		}
		Page->PresetsNote.Reset();
		auto ReadCard = [](const TSharedPtr<FJsonValue>& V, FCard& Out)
		{
			const TSharedPtr<FJsonObject>* CO = nullptr;
			const TSharedPtr<FJsonObject>* Spec = nullptr;
			if (!V.IsValid() || !V->TryGetObject(CO) || !(*CO)->TryGetObjectField(TEXT("spec"), Spec)) return false;
			(*CO)->TryGetStringField(TEXT("title"), Out.Title);
			(*CO)->TryGetStringField(TEXT("sub"), Out.Sub);
			(*CO)->TryGetStringField(TEXT("group"), Out.Group);
			(*CO)->TryGetStringField(TEXT("check"), Out.Check);
			Out.Spec = *Spec;
			return true;
		};
		Page->Cards.Reset();
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			FCard Card;
			if (ReadCard(V, Card)) Page->Cards.Add(MoveTemp(Card));
		}
		Page->Bundles.Reset();
		const TArray<TSharedPtr<FJsonValue>>* BList = nullptr;
		if (O->TryGetArrayField(TEXT("bundles"), BList))
		{
			for (const TSharedPtr<FJsonValue>& V : *BList)
			{
				const TSharedPtr<FJsonObject>* BO = nullptr;
				const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
				if (!V.IsValid() || !V->TryGetObject(BO) || !(*BO)->TryGetArrayField(TEXT("items"), Items)) continue;
				FBundle B;
				(*BO)->TryGetStringField(TEXT("title"), B.Title);
				for (const TSharedPtr<FJsonValue>& IV : *Items)
				{
					FCard Card;
					if (ReadCard(IV, Card)) B.Items.Add({ Card.Title, Card.Check, Card.Spec });
				}
				B.Sub = FString::Printf(TEXT("%d tests"), B.Items.Num());
				Page->Bundles.Add(MoveTemp(B));
			}
		}
		const TArray<TSharedPtr<FJsonValue>>* Checks = nullptr;
		if (O->TryGetArrayField(TEXT("checks"), Checks))
		{
			for (const TSharedPtr<FJsonValue>& V : *Checks)
			{
				const TSharedPtr<FJsonObject>* CO = nullptr;
				const TSharedPtr<FJsonObject>* Spec = nullptr;
				FString Id;
				if (V.IsValid() && V->TryGetObject(CO) && (*CO)->TryGetStringField(TEXT("id"), Id) && Id == TEXT("planning-control")
					&& (*CO)->TryGetObjectField(TEXT("spec"), Spec)) Page->PlanningSpec = *Spec;
			}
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
		Page->RebuildCards();
		Page->RebuildForm();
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
		Self->RebuildCards();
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
		Self->CheckNeeds.Reset();   // TryGetStringArrayField appends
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

void SFSDSBenchPage::CheckOthers()
{
	if (!Client.IsValid() || !bManifestKnown || bLaunching) return;
	for (int32 i = 0; i < Cart.Num(); ++i)
	{
		FCartItem& I = Cart[i];
		if (i == OpenItem || !I.Draft.IsValid()) continue;
		const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
		Body->SetObjectField(TEXT("spec"), BuildSpec(I.Draft, I.Overrides, I.Title));
		FString Key;
		FJsonSerializer::Serialize(Body, TJsonWriterFactory<>::Create(&Key));
		if (Key == I.CheckedKey) continue;
		I.CheckedKey = Key;
		I.bCheckDone = false;
		TWeakPtr<SFSDSBenchPage> Weak = SharedThis(this);
		Client->Post(TEXT("/api/bench/check"), Body, [Weak, Key](const FFSDSMcReply& R)
		{
			TSharedPtr<SFSDSBenchPage> Self = Weak.Pin();
			if (!Self.IsValid()) return;
			const TSharedPtr<FJsonObject> O = R.Object();
			for (FCartItem& Item : Self->Cart)
			{
				if (Item.CheckedKey != Key) continue;
				Item.bCheckDone = true;
				Item.bCheckOk = false;
				Item.Needs.Reset();
				Item.Errors.Reset();
				if (!O.IsValid() || !O->HasField(TEXT("errors")))
				{
					Item.Errors.Add(Self->Unreachable(TEXT("Couldn't check it"), R));
					continue;
				}
				O->TryGetBoolField(TEXT("ok"), Item.bCheckOk);
				O->TryGetStringArrayField(TEXT("errors"), Item.Errors);
				O->TryGetStringArrayField(TEXT("needs"), Item.Needs);
			}
		});
	}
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
		Self->Own.Reset();
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			const TSharedPtr<FJsonObject>* PO = nullptr;
			if (!V.IsValid() || !V->TryGetObject(PO)) continue;
			FBundle B;
			FString Id;
			bool bMine = false;
			(*PO)->TryGetStringField(TEXT("id"), Id);
			(*PO)->TryGetStringField(TEXT("title"), B.Title);
			(*PO)->TryGetBoolField(TEXT("mine"), bMine);
			B.Sub = bMine ? TEXT("your preset") : TEXT("team preset");
			B.bOwn = true;
			const TSharedPtr<FJsonObject>* Spec = nullptr;
			const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
			if ((*PO)->TryGetObjectField(TEXT("spec"), Spec)) B.Items.Add({ B.Title, Id, *Spec });
			else if ((*PO)->TryGetArrayField(TEXT("items"), Items))
			{
				for (const TSharedPtr<FJsonValue>& IV : *Items)
				{
					const TSharedPtr<FJsonObject>* IO = nullptr;
					const TSharedPtr<FJsonObject>* IS = nullptr;
					FString Check;
					if (!IV.IsValid() || !IV->TryGetObject(IO) || !(*IO)->TryGetObjectField(TEXT("spec"), IS)) continue;
					(*IO)->TryGetStringField(TEXT("check"), Check);
					B.Items.Add({ FString::Printf(TEXT("%s %d"), *B.Title, B.Items.Num() + 1), Check, *IS });
				}
				B.Sub += FString::Printf(TEXT(", %d tests"), B.Items.Num());
			}
			if (B.Items.Num() > 0) Self->Own.Add(MoveTemp(B));
		}
		Self->RebuildCards();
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

bool SFSDSBenchPage::UsesWorkingCopy() const
{
	return CodeRef(TEXT("ifssim")).IsEmpty() || CodeRef(TEXT("pipeline")).IsEmpty();
}

void SFSDSBenchPage::LaunchOnRunner()
{
	SetNote(FString(), false);
	if (!UsesWorkingCopy()) { PostNext(FString()); return; }
	// The host takes the snapshot: it has the checkout and the git credentials (the backend's container has neither).
	const FString Repo = RepoDir();
	bool bLoginOk = !BwLogin.IsEmpty();
	for (const TCHAR C : BwLogin) bLoginOk = bLoginOk && (FChar::IsAlnum(C) || C == TEXT('-'));   // it goes into a shell line
	if (Repo.IsEmpty() || !bLoginOk)
	{
		bLaunching = false;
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
		bLaunching = false;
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
			Self->bLaunching = false;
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
			if (State == TEXT("done")) { S->PostNext(Id); return; }
			O->TryGetStringField(TEXT("error"), Err);
			S->bLaunching = false;
			S->SetNote(FString::Printf(TEXT("Couldn't snapshot your working copy: %s"), *Err), true);
		});
		return EActiveTimerReturnType::Continue;
	};
	RegisterActiveTimer(1.5f, FWidgetActiveTimerDelegate::CreateLambda([Tick](double T, float D) { return (*Tick)(T, D); }));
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

void SFSDSBenchPage::PollSignInShown()
{
	const double T = FPlatformTime::Seconds();
	if (IsActive.Get(true)) return;
	if (SignInWaitUntil > 0.0 && T >= SignInRetryAt) { SignInRetryAt = T + 30.0; StartSignIn(); }
	if (bBwSigning && T >= NextSignInPoll) PollSignIn();
	if (T < NextBw) return;
	FetchBenchweb();
	NextBw = T + 30.0;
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
		if (O->TryGetStringField(TEXT("url"), Url) && !Url.IsEmpty() && (Self->BwUrlText.IsEmpty() || Self->BwUrlText == TeamBenchweb)) Self->BwUrlText = Url;
		Self->BwUrl = Url;
		if (Self->bBwSignedIn != bWas)
		{
			if (Self->bBwSignedIn) Self->FetchOwnPresets();
			else
			{
				Self->Own.Reset();
				Self->RebuildCards();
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
			const double Now = FPlatformTime::Seconds();
			// without the team's code nothing is starting it
			const bool bNoCode = !R.Reached() && FFSDSStackStarter::FindComposeDir().IsEmpty();
			if (!R.Reached() && !bNoCode && (Self->SignInWaitUntil == 0.0 || Now < Self->SignInWaitUntil))
			{
				// the sim is starting it: ask again shortly
				if (Self->SignInWaitUntil == 0.0) Self->SignInWaitUntil = Now + 240.0;
				Self->SignInRetryAt = Now + 3.0;
				return;
			}
			Self->SignInWaitUntil = 0.0;
			Self->BwError = R.Reached() ? R.Error
				: bNoCode ? TEXT("the team's code isn't on this PC. ") + FFSDSStackStarter::NoCodeHint()
				: FString::Printf(TEXT("the backend didn't start: check %s is running, then try again"), FFSDSStackStarter::DockerApp());
			Self->RebuildTarget();
			return;
		}
		Self->SignInWaitUntil = 0.0;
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
			Self->BwLogin.Reset();
			Self->Runners.Reset();
			Self->Own.Reset();   // that person's saved presets
			Self->RebuildCards();
			if (Self->bRunner) Self->PickTarget(0);
			Self->NextQueue = 0.0;
			Self->RebuildTarget();
		}
	});
}

/** The Target choice (this machine, each runner) and the sign-in card under the QUEUE bar. */
void SFSDSBenchPage::RebuildTarget()
{
	if (TargetBox.IsValid())
	{
		TargetBox->ClearChildren();
		TargetBox->AddSlot().AutoHeight().HAlign(HAlign_Left).Padding(0, 0, 0, 4)
		[
			BenchUi::Choice(LOCTEXT("Local", "This PC"), [this]() { return !bRunner; }, [this]() { if (bRunner) PickTarget(0); })
		];
		for (const FRunner& R : Runners)
		{
			const int32 Id = R.Id;
			const FText Label = R.bOnline ? FText::FromString(R.Name) : FText::Format(LOCTEXT("RunnerOffline", "{0} (offline)"), FText::FromString(R.Name));
			TargetBox->AddSlot().AutoHeight().HAlign(HAlign_Left).Padding(0, 0, 0, 4)
			[
				BenchUi::Choice(Label, [this, Id]() { return bRunner && RunnerId == Id; }, [this, Id]() { PickTarget(Id); },
					FText::FromString(R.bMayLaunch ? FString::Printf(TEXT("Runs on %s through the benchweb."), *R.Name) : FString::Printf(TEXT("%s only takes its owner's jobs."), *R.Name)),
					R.bMayLaunch)
			];
		}
		if (bBwSignedIn)
		{
			TargetBox->AddSlot().AutoHeight().HAlign(HAlign_Left).VAlign(VAlign_Center).Padding(0, 4, 0, 4)
			[
				SNew(STextBlock).Text(FText::Format(LOCTEXT("BwAs", "benchweb: {0}"), FText::FromString(BwLogin)))
					.Font(BenchUi::Font(9)).ColorAndOpacity(BenchUi::Muted)
			];
			TargetBox->AddSlot().AutoHeight().HAlign(HAlign_Left).Padding(0, 0, 0, 4)
			[
				BenchUi::Button(LOCTEXT("BwSignOut", "Sign out"), BenchUi::PlainBtn, [this]() { SignOut(); })
			];
			TargetBox->AddSlot().AutoHeight().HAlign(HAlign_Left)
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
			TargetBox->AddSlot().AutoHeight().HAlign(HAlign_Left).Padding(0, 4, 0, 0)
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
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 4)
			[
				SNew(STextBlock).Text(LOCTEXT("BwAddress", "Benchweb address")).Font(BenchUi::Font(10, TEXT("Bold"))).ColorAndOpacity(BenchUi::Ink)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 4)
			[
				SNew(SEditableTextBox)
				.Text_Lambda([this]() { return FText::FromString(BwUrlText); })
				.HintText(LOCTEXT("BwAddressHint", "https://benchweb.example.org"))
				.OnTextChanged_Lambda([this](const FText& T) { BwUrlText = T.ToString(); })
				.OnTextCommitted_Lambda([this](const FText& T, ETextCommit::Type C) { BwUrlText = T.ToString(); if (C == ETextCommit::OnEnter) StartSignIn(); })
				.Font(BenchUi::Font(10))
			]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left)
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

#undef LOCTEXT_NAMESPACE
