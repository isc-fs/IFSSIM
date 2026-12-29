#include "UI/SFSDSParamsBox.h"

#include "UI/FSDSMissionControlClient.h"
#include "UI/FSDSWidgets.h"

#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWrapBox.h"

#define LOCTEXT_NAMESPACE "FSDSParamsBox"

// Always qualified: the UI files share unity blobs.
namespace ParamsUi
{
	/** A spec's value as typed: a queued job's are numbers and booleans. */
	FString Text(const TSharedPtr<FJsonValue>& V)
	{
		FString S;
		if (!V.IsValid()) return S;
		if (V->Type == EJson::String) return V->AsString();
		if (V->Type == EJson::Boolean) return V->AsBool() ? TEXT("true") : TEXT("false");
		if (V->Type == EJson::Number)
		{
			const double N = V->AsNumber();
			if (N == FMath::RoundToDouble(N) && FMath::Abs(N) < 1e15) return FString::Printf(TEXT("%lld"), (long long)N);
			// every digit it needs and no more: SanitizeFloat stops at 6 decimals
			const FString Short = FString::Printf(TEXT("%.15g"), N);
			return FCString::Atod(*Short) == N ? Short : FString::Printf(TEXT("%.17g"), N);
		}
		const auto Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&S);
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (V->TryGetArray(A)) FJsonSerializer::Serialize(*A, Writer);
		return S;
	}

	/** "component|name" -> its values (more than one is a sweep). */
	TMap<FString, TArray<FString>> Changes(const TSharedPtr<FJsonObject>& Spec)
	{
		TMap<FString, TArray<FString>> Out;
		const TSharedPtr<FJsonObject>* P = nullptr;
		if (!Spec.IsValid()) return Out;
		if (Spec->TryGetObjectField(TEXT("pipeline"), P))
		{
			for (const auto& Comp : (*P)->Values)
			{
				const TSharedPtr<FJsonObject>* Values = nullptr;
				if (!Comp.Value.IsValid() || !Comp.Value->TryGetObject(Values)) continue;
				for (const auto& V : (*Values)->Values) Out.Add(FString(*Comp.Key) + TEXT("|") + FString(*V.Key), { Text(V.Value) });
			}
		}
		if (Spec->TryGetObjectField(TEXT("sweep"), P))
		{
			for (const auto& S : (*P)->Values)
			{
				FString Path(*S.Key), Comp, Name;
				const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
				if (!Path.RemoveFromStart(TEXT("pipeline.")) || !Path.Split(TEXT("."), &Comp, &Name) || !S.Value->TryGetArray(A)) continue;
				TArray<FString>& Values = Out.Add(Comp + TEXT("|") + Name);
				for (const TSharedPtr<FJsonValue>& V : *A) Values.Add(Text(V));
			}
		}
		return Out;
	}

	/**
	 * Writes a parameter's change into the spec, as the benchweb does; none when every value is empty. A comparison
	 * keeps its empty values, so that it is refused until each is filled in.
	 */
	void Set(const TSharedPtr<FJsonObject>& Spec, const FString& Comp, const FString& Name, TArray<FString> Values)
	{
		if (!Spec.IsValid()) return;
		if (!Values.ContainsByPredicate([](const FString& V) { return !V.IsEmpty(); })) Values.Reset();
		auto Child = [](const TSharedPtr<FJsonObject>& Of, const FString& Field)
		{
			const TSharedPtr<FJsonObject>* C = nullptr;
			return Of->TryGetObjectField(Field, C) ? *C : TSharedPtr<FJsonObject>(MakeShared<FJsonObject>());
		};
		auto Keep = [&Spec](const TCHAR* Field, const TSharedPtr<FJsonObject>& C)
		{
			if (C->Values.Num() > 0) Spec->SetObjectField(Field, C);
			else Spec->RemoveField(Field);
		};
		const TSharedPtr<FJsonObject> Pipeline = Child(Spec, TEXT("pipeline"));
		const TSharedPtr<FJsonObject> One = Child(Pipeline, Comp);
		if (Values.Num() == 1) One->SetStringField(Name, Values[0]);
		else One->RemoveField(Name);
		if (One->Values.Num() > 0) Pipeline->SetObjectField(Comp, One);
		else Pipeline->RemoveField(Comp);
		Keep(TEXT("pipeline"), Pipeline);

		const TSharedPtr<FJsonObject> Sweep = Child(Spec, TEXT("sweep"));
		const FString Path = FString::Printf(TEXT("pipeline.%s.%s"), *Comp, *Name);
		if (Values.Num() > 1)
		{
			TArray<TSharedPtr<FJsonValue>> A;
			for (const FString& V : Values) A.Add(MakeShared<FJsonValueString>(V));
			Sweep->SetArrayField(Path, A);
		}
		else Sweep->RemoveField(Path);
		Keep(TEXT("sweep"), Sweep);
	}

	TSharedRef<SWidget> Value(const FString& Of)
	{
		return FSDSUi::Text(FText::FromString(Of), 10, FSlateColor(FSDSTheme::Ink), TEXT("Mono"));
	}
}

void SFSDSParamsBox::Construct(const FArguments& InArgs)
{
	Client = InArgs._Client;
	ChildSlot
	[
		SNew(SVerticalBox)
		// shown with changes even without the backend's answer: they are in the spec either way
		.Visibility_Lambda([this]()
		{
			return Comps.Num() > 0 || (Spec && ParamsUi::Changes(Spec()).Num() > 0) ? EVisibility::Visible : EVisibility::Collapsed;
		})
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
		[
			FSDSUi::Text(TAttribute<FText>::CreateLambda([this]()
				{
					const int32 N = Spec ? ParamsUi::Changes(Spec()).Num() : 0;
					return N == 0 ? LOCTEXT("Heading", "PARAMETERS FOR THIS TEST")
						: FText::Format(LOCTEXT("HeadingN", "PARAMETERS FOR THIS TEST ({0} changed)"), N);
				}), 10, FSlateColor(FSDSTheme::Gold), TEXT("Bold"))
		]
		+ SVerticalBox::Slot().AutoHeight() [ SAssignNew(Chips, SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(4.f, 4.f)) ]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SAssignNew(Tabs, SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(4.f, 4.f))
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0).HAlign(HAlign_Left)
		[
			SNew(SBox).WidthOverride(320.f)
			[
				SNew(SEditableTextBox)
				.Font(FSDSTheme::Font(10))
				.HintText(LOCTEXT("Search", "Search parameters"))
				.OnTextChanged_Lambda([this](const FText& T)
				{
					const FString Now = T.ToString().TrimStartAndEnd();
					if (Now == Query) return;
					Query = Now;
					RebuildRows();
				})
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
		[
			FSDSUi::Muted(TAttribute<FText>::CreateLambda([this]()
				{
					return FText::FromString(!Why.IsEmpty() ? Why : FString::Printf(
						TEXT("Each value is what %s has now. Type another to change it for this test."), *Source));
				}), 9)
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
		[
			SNew(SBox).MaxDesiredHeight(320.f)
			[
				SNew(SScrollBox)
				+ SScrollBox::Slot() [ SAssignNew(List, SVerticalBox) ]
			]
		]
	];
	RegisterActiveTimer(0.25f, FWidgetActiveTimerDelegate::CreateSP(this, &SFSDSParamsBox::Poll));
}

TSharedRef<FJsonObject> SFSDSParamsBox::Ask(const TSharedPtr<FJsonObject>& Of) const
{
	const TSharedRef<FJsonObject> S = MakeShared<FJsonObject>();
	const TSharedPtr<FJsonObject>* Benchmarks = nullptr;
	if (Of.IsValid() && Of->TryGetObjectField(TEXT("benchmarks"), Benchmarks)) S->SetObjectField(TEXT("benchmarks"), *Benchmarks);
	const FString Ref = CodeRef ? CodeRef() : FString();
	if (!Ref.IsEmpty())
	{
		const TSharedRef<FJsonObject> Code = MakeShared<FJsonObject>();
		Code->SetStringField(TEXT("pipeline"), Ref);
		S->SetObjectField(TEXT("code"), Code);
	}
	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetObjectField(TEXT("spec"), S);
	return Body;
}

EActiveTimerReturnType SFSDSParamsBox::Poll(double Now, float Dt)
{
	const TSharedPtr<FJsonObject> S = Spec ? Spec() : nullptr;
	if (!Client.IsValid() || !S.IsValid()) return EActiveTimerReturnType::Continue;
	const TSharedRef<FJsonObject> Body = Ask(S);
	FString Json;
	FJsonSerializer::Serialize(Body, TJsonWriterFactory<>::Create(&Json));
	const FString NewKey = FString::Printf(TEXT("%p %s"), S.Get(), *Json);
	if (NewKey == Key) return EActiveTimerReturnType::Continue;
	Key = NewKey;
	Typed = ParamsUi::Changes(S);
	Said.Reset();
	RebuildChips();
	const int32 Mine = ++Serial;
	TWeakPtr<SFSDSParamsBox> Weak = SharedThis(this);
	Client->Post(TEXT("/api/bench/params"), Body, [Weak, Mine](const FFSDSMcReply& R)
	{
		TSharedPtr<SFSDSParamsBox> Self = Weak.Pin();
		if (!Self.IsValid() || Mine != Self->Serial) return;
		Self->Comps.Reset();
		const TSharedPtr<FJsonObject> O = R.Object();
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (!R.Ok() || !O.IsValid() || !O->TryGetArrayField(TEXT("components"), List))
		{
			// no backend, or one older than this: asked again when the test changes
			Self->Why = TEXT("Parameter values can't be read from Mission Control now.");
			Self->Tabs->ClearChildren();
			Self->RebuildChips();
			Self->RebuildRows();
			return;
		}
		O->TryGetStringField(TEXT("why"), Self->Why);
		O->TryGetStringField(TEXT("source"), Self->Source);
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			const TSharedPtr<FJsonObject>* CO = nullptr;
			const TArray<TSharedPtr<FJsonValue>>* Params = nullptr;
			if (!V->TryGetObject(CO) || !(*CO)->TryGetArrayField(TEXT("params"), Params)) continue;
			FComp C;
			(*CO)->TryGetStringField(TEXT("id"), C.Id);
			(*CO)->TryGetStringField(TEXT("title"), C.Title);
			for (const TSharedPtr<FJsonValue>& PV : *Params)
			{
				const TSharedPtr<FJsonObject>* PO = nullptr;
				if (!PV->TryGetObject(PO)) continue;
				FParam P;
				(*PO)->TryGetStringField(TEXT("name"), P.Name);
				(*PO)->TryGetStringField(TEXT("shown"), P.Shown);
				(*PO)->TryGetStringField(TEXT("help"), P.Help);
				C.Params.Add(MoveTemp(P));
			}
			Self->Comps.Add(MoveTemp(C));
		}
		if (!Self->Comps.ContainsByPredicate([&Self](const FComp& C) { return C.Id == Self->Tab; }))
		{
			const FComp* Control = Self->Comps.FindByPredicate([](const FComp& C) { return C.Id == TEXT("control_node"); });
			Self->Tab = Control ? Control->Id : Self->Comps.Num() > 0 ? Self->Comps[0].Id : FString();
		}
		Self->Tabs->ClearChildren();
		for (const FComp& C : Self->Comps)
		{
			SFSDSParamsBox* Box = Self.Get();
			Self->Tabs->AddSlot()
			[
				FSDSUi::Choice(FText::FromString(C.Title), [Box, Id = C.Id]() { return Box->Query.IsEmpty() && Box->Tab == Id; },
					[Box, Id = C.Id]() { Box->Tab = Id; Box->RebuildRows(); })
			];
		}
		Self->RebuildChips();
		Self->RebuildRows();
	});
	return EActiveTimerReturnType::Continue;
}

void SFSDSParamsBox::RebuildChips()
{
	if (!Chips.IsValid() || !Spec) return;
	Chips->ClearChildren();
	const TMap<FString, TArray<FString>> Changed = ParamsUi::Changes(Spec());
	if (Changed.Num() == 0)
	{
		Chips->AddSlot() [ FSDSUi::Muted(LOCTEXT("None", "Nothing changed here.")) ];
		return;
	}
	for (const TPair<FString, TArray<FString>>& C : Changed)
	{
		FString Comp, Name;
		C.Key.Split(TEXT("|"), &Comp, &Name);
		const FComp* Runs = Comps.FindByPredicate([&Comp](const FComp& X) { return X.Id == Comp; });
		const FParam* P = Runs ? Runs->Params.FindByPredicate([&Name](const FParam& X) { return X.Name == Name; }) : nullptr;
		const FString Wrong = Comps.Num() > 0 && !Runs ? TEXT(" (not run by this test: not sent)")
			: Why.IsEmpty() && Runs && !P ? TEXT(" (not on this code)") : TEXT("");
		const FString Text = FString::Printf(TEXT("%s  %s%s%s   remove"), *Name,
			P ? *(P->Shown + TEXT(" -> ")) : TEXT("= "), *FString::Join(C.Value, TEXT(" / ")), *Wrong);
		Chips->AddSlot()
		[
			FSDSUi::Button(FText::FromString(Text), Wrong.IsEmpty() ? FSDSUi::EKind::Plain : FSDSUi::EKind::Bad,
				[this, Comp, Name]()
				{
					ParamsUi::Set(Spec(), Comp, Name, {});
					Typed.Remove(Comp + TEXT("|") + Name);
					RebuildChips();
					RebuildRows();
					if (OnChanged) OnChanged();
				})
		];
	}
	if (Others && Others().Num() > 0)
	{
		Chips->AddSlot() [ FSDSUi::Button(LOCTEXT("Copy", "Use in every test that can"), FSDSUi::EKind::Plain, [this]() { CopyToOthers(); }) ];
	}
	if (!Said.IsEmpty()) Chips->AddSlot() [ FSDSUi::Muted(FText::FromString(Said)) ];
}

void SFSDSParamsBox::RebuildRows()
{
	if (!List.IsValid() || !Spec) return;
	List->ClearChildren();
	const TMap<FString, TArray<FString>> Changed = ParamsUi::Changes(Spec());
	TArray<TPair<const FComp*, const FParam*>> Rows;
	for (const FComp& C : Comps)
	{
		for (const FParam& P : C.Params)
		{
			if (Query.IsEmpty() ? C.Id == Tab : P.Name.Contains(Query)) Rows.Emplace(&C, &P);
		}
	}
	// the changed ones first
	Rows.StableSort([&Changed](const TPair<const FComp*, const FParam*>& A, const TPair<const FComp*, const FParam*>& B)
	{
		return Changed.Contains(A.Key->Id + TEXT("|") + A.Value->Name) && !Changed.Contains(B.Key->Id + TEXT("|") + B.Value->Name);
	});
	if (Rows.Num() == 0 && Why.IsEmpty())
	{
		List->AddSlot().AutoHeight() [ FSDSUi::Muted(LOCTEXT("NoMatch", "No parameter with that name in what this test runs.")) ];
	}
	for (const TPair<const FComp*, const FParam*>& R : Rows)
	{
		const FString Comp = R.Key->Id, Name = R.Value->Name, Id = Comp + TEXT("|") + Name, Now = R.Value->Shown;
		TSharedRef<SVerticalBox> Words = SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight() [ FSDSUi::Text(FText::FromString(Name), 10, FSlateColor(FSDSTheme::Ink), TEXT("Bold")) ];
		if (!R.Value->Help.IsEmpty()) Words->AddSlot().AutoHeight() [ FSDSUi::Muted(FText::FromString(R.Value->Help), 9) ];
		if (!Query.IsEmpty()) Words->AddSlot().AutoHeight() [ FSDSUi::Muted(FText::FromString(R.Key->Title), 9) ];

		TArray<FString>& Boxes = Typed.FindOrAdd(Id);
		if (Boxes.Num() == 0) Boxes.Add(FString());
		TSharedRef<SVerticalBox> Inputs = SNew(SVerticalBox);
		for (int32 i = 0; i < Boxes.Num(); ++i)
		{
			Inputs->AddSlot().AutoHeight().Padding(0, 0, 0, 2)
			[
				SNew(SEditableTextBox)
				.Font(FSDSTheme::Font(10))
				.HintText(i ? LOCTEXT("Another", "another") : LOCTEXT("New", "new value"))
				.Text(FText::FromString(Boxes[i]))
				.OnTextChanged_Lambda([this, Comp, Name, Id, i](const FText& T)
				{
					TArray<FString>* Values = Typed.Find(Id);
					const FString V = T.ToString().TrimStartAndEnd();
					if (!Values || !Values->IsValidIndex(i) || (*Values)[i] == V) return;
					(*Values)[i] = V;
					ParamsUi::Set(Spec(), Comp, Name, *Values);
					RebuildChips();
					if (OnChanged) OnChanged();
				})
			];
		}
		// a nested one can't be swept: the spec's sweep keys are dotted paths
		if (!Name.Contains(TEXT(".")))
		{
			Inputs->AddSlot().AutoHeight().HAlign(HAlign_Left)
			[
				FSDSUi::LinkButton(LOCTEXT("Compare", "+ compare"), [this, Comp, Name, Id, Now]()
				{
					TArray<FString>& Values = Typed.FindOrAdd(Id);
					if (Values.Num() == 1 && Values[0].IsEmpty()) Values[0] = Now;   // against the value now
					Values.Add(FString());
					ParamsUi::Set(Spec(), Comp, Name, Values);
					RebuildChips();
					RebuildRows();
					if (OnChanged) OnChanged();
				}, 9)
			];
		}
		List->AddSlot().AutoHeight().Padding(0, 0, 8, 6)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f) [ Words ]
			+ SHorizontalBox::Slot().AutoWidth().Padding(8, 0)
			[
				SNew(SBox).WidthOverride(120.f) [ ParamsUi::Value(Now) ]
			]
			+ SHorizontalBox::Slot().AutoWidth() [ SNew(SBox).WidthOverride(170.f) [ Inputs ] ]
		];
	}
}

void SFSDSParamsBox::CopyToOthers()
{
	if (!Client.IsValid() || !Spec || !Others) return;
	const TMap<FString, TArray<FString>> Changed = ParamsUi::Changes(Spec());
	const TSharedRef<int32> Left = MakeShared<int32>(0), Copied = MakeShared<int32>(0);
	const FSpecs Targets = Others();
	*Left = Targets.Num();
	TWeakPtr<SFSDSParamsBox> Weak = SharedThis(this);
	for (const TSharedPtr<FJsonObject>& Other : Targets)
	{
		// which components that test runs
		Client->Post(TEXT("/api/bench/params"), Ask(Other), [Weak, Other, Changed, Left, Copied](const FFSDSMcReply& R)
		{
			TSharedPtr<SFSDSParamsBox> Self = Weak.Pin();
			if (!Self.IsValid()) return;
			const TSharedPtr<FJsonObject> O = R.Object();
			const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
			TSet<FString> Runs;
			if (R.Ok() && O.IsValid() && O->TryGetArrayField(TEXT("components"), List))
			{
				for (const TSharedPtr<FJsonValue>& V : *List) Runs.Add(V->AsObject()->GetStringField(TEXT("id")));
			}
			bool bAny = false;
			for (const TPair<FString, TArray<FString>>& C : Changed)
			{
				FString Comp, Name;
				C.Key.Split(TEXT("|"), &Comp, &Name);
				if (!Runs.Contains(Comp)) continue;
				ParamsUi::Set(Other, Comp, Name, C.Value);
				bAny = true;
			}
			if (bAny) ++*Copied;
			if (--*Left > 0) return;
			Self->Said = FString::Printf(TEXT("Copied to %d other test%s that can use it."), *Copied, *Copied == 1 ? TEXT("") : TEXT("s"));
			Self->RebuildChips();
			if (Self->OnChanged) Self->OnChanged();
		});
	}
}

#undef LOCTEXT_NAMESPACE
