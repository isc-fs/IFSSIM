#pragma once

#include "CoreMinimal.h"
#include "UI/FSDSTheme.h"
#include "HAL/PlatformProcess.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SNullWidget.h"
#include "Widgets/Text/STextBlock.h"

/** The few widgets the menu's pages share, so they look as one page. */
namespace FSDSUi
{
	inline const FSlateBrush* White() { return FCoreStyle::Get().GetBrush("WhiteBrush"); }

	inline TSharedRef<STextBlock> Text(const TAttribute<FText>& Value, int32 Size = 10,
		const TAttribute<FSlateColor>& Color = FSlateColor(FSDSTheme::Ink), const TCHAR* Weight = TEXT("Regular"))
	{
		return SNew(STextBlock).Text(Value).Font(FSDSTheme::Font(Size, Weight)).ColorAndOpacity(Color).AutoWrapText(true);
	}

	inline TSharedRef<STextBlock> Muted(const TAttribute<FText>& Value, int32 Size = 10)
	{
		return Text(Value, Size, FSlateColor(FSDSTheme::Muted));
	}

	inline TSharedRef<STextBlock> Title(const TAttribute<FText>& Value)
	{
		return Text(Value, 20, FSlateColor(FLinearColor::White), TEXT("Title"));
	}

	/** A section's small capital label. */
	inline TSharedRef<STextBlock> Label(const TAttribute<FText>& Value)
	{
		return Text(Value, 9, FSlateColor(FSDSTheme::Muted), TEXT("Mono"));
	}

	enum class EKind : uint8 { Plain, Go, Bad };

	inline TSharedRef<SButton> Button(const TAttribute<FText>& Value, EKind Kind, TFunction<void()> OnClick,
		const TAttribute<bool>& Enabled = true, int32 Size = 10)
	{
		return SNew(SButton)
			.IsFocusable(false)
			.ButtonStyle(&FSDSTheme::FlatButton())
			.ButtonColorAndOpacity(Kind == EKind::Go ? FSDSTheme::GoBtn : Kind == EKind::Bad ? FSDSTheme::Rgb(74, 32, 30) : FSDSTheme::Line)
			.ContentPadding(FMargin(12.f, 5.f))
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			.IsEnabled(Enabled)
			.OnClicked_Lambda([OnClick]() { OnClick(); return FReply::Handled(); })
			[
				SNew(STextBlock).Text(Value).Font(FSDSTheme::Font(Size, TEXT("Bold"))).ColorAndOpacity(FLinearColor::White)
			];
	}

	/** Text that does something when clicked. bWrap false for a short one in an auto-sized slot, which
	 *  wrapping would break in two at a scale below 1. */
	inline TSharedRef<SButton> LinkButton(const TAttribute<FText>& Value, TFunction<void()> OnClick, int32 Size = 10, bool bWrap = true)
	{
		return SNew(SButton)
			.IsFocusable(false)
			.ButtonStyle(&FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("NoBorder"))
			.ContentPadding(FMargin(0.f, 2.f))
			.OnClicked_Lambda([OnClick]() { OnClick(); return FReply::Handled(); })
			[
				SNew(STextBlock).Text(Value).Font(FSDSTheme::Font(Size, TEXT("Bold"))).ColorAndOpacity(FSDSTheme::Link).AutoWrapText(bWrap)
			];
	}

	/** A tab: plain text, underlined in gold when its page is open. */
	inline TSharedRef<SWidget> Tab(const FText& Value, TFunction<bool()> IsHere, TFunction<void()> OnClick, int32 Size = 12)
	{
		return SNew(SButton)
			.IsFocusable(false)
			.ButtonStyle(&FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("NoBorder"))
			.ContentPadding(FMargin(0.f))
			.OnClicked_Lambda([OnClick]() { OnClick(); return FReply::Handled(); })
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(2.f, 4.f)
				[
					SNew(STextBlock).Text(Value)
					.Font(FSDSTheme::Font(Size, TEXT("Bold")))
					.ColorAndOpacity_Lambda([IsHere]() { return FSlateColor(IsHere() ? FLinearColor::White : FSDSTheme::Link); })
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SBox).HeightOverride(2.f)
					[
						SNew(SBorder).BorderImage(White())
						.BorderBackgroundColor_Lambda([IsHere]() { return FSlateColor(IsHere() ? FSDSTheme::Gold : FLinearColor::Transparent); })
					]
				]
			];
	}

	/** One of a set: when on, a white edge and a gold line under it. */
	inline TSharedRef<SWidget> Choice(const TAttribute<FText>& Value, TFunction<bool()> IsOn, TFunction<void()> OnPick,
		const FText& Tip = FText::GetEmpty(), const TAttribute<bool>& Enabled = true, int32 Size = 10)
	{
		return SNew(SButton)
			.IsFocusable(false)
			.ButtonStyle(&FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("NoBorder"))
			.ContentPadding(FMargin(0.f))
			.ToolTipText(Tip)
			.IsEnabled(Enabled)
			.OnClicked_Lambda([OnPick]() { OnPick(); return FReply::Handled(); })
			[
				SNew(SBorder).BorderImage(White()).Padding(1.f)
				.BorderBackgroundColor_Lambda([IsOn]() { return FSlateColor(IsOn() ? FLinearColor::White : FSDSTheme::Line); })
				[
					SNew(SBorder).BorderImage(White()).Padding(0.f)
					.BorderBackgroundColor_Lambda([IsOn]() { return FSlateColor(IsOn() ? FSDSTheme::Line : FSDSTheme::Card); })
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(10.f, 5.f, 10.f, 3.f)
						[
							SNew(STextBlock).Text(Value).Font(FSDSTheme::Font(Size, TEXT("Bold")))
							.ColorAndOpacity_Lambda([IsOn, Enabled]() { return FSlateColor(!Enabled.Get() ? FSDSTheme::Edge : IsOn() ? FLinearColor::White : FSDSTheme::Ink); })
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SBox).HeightOverride(3.f)
							[
								SNew(SBorder).BorderImage(White())
								.BorderBackgroundColor_Lambda([IsOn]() { return FSlateColor(IsOn() ? FSDSTheme::Gold : FLinearColor::Transparent); })
							]
						]
					]
				]
			];
	}

	/** A card: its content on the card colour, with a thin line round it. */
	inline TSharedRef<SWidget> Box(TSharedRef<SWidget> Content, const FMargin& Padding = FMargin(14.f, 10.f))
	{
		return SNew(SBorder).BorderImage(White()).BorderBackgroundColor(FSDSTheme::Line).Padding(1.f)
			[
				SNew(SBorder).BorderImage(White()).BorderBackgroundColor(FSDSTheme::Card).Padding(Padding) [ Content ]
			];
	}

	/** "2026-11-12T09:41:07+00:00" as local "09:41", or the date too when not today. */
	inline FString When(const FString& Iso)
	{
		FDateTime Utc;
		if (!FDateTime::ParseIso8601(*Iso, Utc)) return FString();
		const FDateTime Local = Utc + (FDateTime::Now() - FDateTime::UtcNow());
		return Local.GetDate() == FDateTime::Now().GetDate() ? Local.ToString(TEXT("%H:%M"))
			: Local.ToString(TEXT("%Y-%m-%d %H:%M"));
	}
}
