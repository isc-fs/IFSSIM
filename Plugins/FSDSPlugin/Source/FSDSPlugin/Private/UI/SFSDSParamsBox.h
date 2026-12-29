#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Widgets/SCompoundWidget.h"

class SVerticalBox;
class SWrapBox;
class FFSDSMissionControlClient;

/**
 * The open test's pipeline parameters, as the benchweb's Launch page has them (cart.js, "Parameters for
 * this test"): search them, see each one's value now, type another, or several to compare. POST
 * /api/bench/params says which components the test runs and their params.yaml at its code. A change goes
 * in the spec as the benchweb writes it (pipeline.<component>.<name>, or sweep for several values) with
 * the text as typed: the backend gives it the parameter's type when it checks and queues it.
 */
class SFSDSParamsBox : public SCompoundWidget
{
public:
	using FSpecs = TArray<TSharedPtr<FJsonObject>>;

	SLATE_BEGIN_ARGS(SFSDSParamsBox) {}
		SLATE_ARGUMENT(TSharedPtr<FFSDSMissionControlClient>, Client)
	SLATE_END_ARGS()

	/** The open test's spec (changed in place), the pipeline ref it runs, and the other tests' specs. */
	TFunction<TSharedPtr<FJsonObject>()> Spec;
	TFunction<FString()> CodeRef;
	TFunction<FSpecs()> Others;
	/** A value changed. */
	TFunction<void()> OnChanged;

	void Construct(const FArguments& InArgs);
	/** Reads the values again (the checkout's file may have changed). */
	void Invalidate() { Key.Reset(); }

private:
	struct FParam { FString Name, Shown, Help; };
	struct FComp { FString Id, Title; TArray<FParam> Params; };

	EActiveTimerReturnType Poll(double Now, float Dt);
	TSharedRef<FJsonObject> Ask(const TSharedPtr<FJsonObject>& Of) const;
	void RebuildChips();
	void RebuildRows();
	void CopyToOthers();

	TSharedPtr<FFSDSMissionControlClient> Client;
	TArray<FComp> Comps;
	FString Key, Why, Source, Tab, Query, Said;
	int32 Serial = 0;
	/** "component|name": what its boxes hold, including one still empty. */
	TMap<FString, TArray<FString>> Typed;
	TSharedPtr<SWrapBox> Chips, Tabs;
	TSharedPtr<SVerticalBox> List;
};
