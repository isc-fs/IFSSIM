#pragma once

#include "CoreMinimal.h"
#include "Brushes/SlateColorBrush.h"
#include "Fonts/CompositeFont.h"
#include "Fonts/SlateFontInfo.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "Styling/SlateTypes.h"
#include "Styling/CoreStyle.h"

/**
 * The team's style for the sim's pages, as the benchweb has it (IFS-DV-BENCHWEB's
 * app.css, its dark mode: the pages sit over the 3D scene). Jost SemiBold titles,
 * IBM Plex Sans text, IBM Plex Mono labels; green RAL 6005, gold RAL 1003 as an
 * accent only. Change a colour or a font here, not in a page.
 */
namespace FSDSTheme
{
	inline FLinearColor Rgb(uint8 R, uint8 G, uint8 B) { return FLinearColor::FromSRGBColor(FColor(R, G, B)); }

	inline const FLinearColor Green = Rgb(6, 66, 41);
	inline const FLinearColor GreenDeep = Rgb(2, 40, 25);
	inline const FLinearColor Gold = Rgb(255, 184, 29);
	inline const FLinearColor Ground = Rgb(11, 23, 18);
	inline const FLinearColor Card = Rgb(16, 33, 26);
	inline const FLinearColor Soft = Rgb(21, 42, 33);
	inline const FLinearColor Line = Rgb(43, 66, 54);
	inline const FLinearColor Edge = Rgb(125, 138, 130);
	inline const FLinearColor Ink = Rgb(239, 236, 229);
	inline const FLinearColor Muted = Rgb(169, 166, 157);
	inline const FLinearColor Good = Rgb(92, 203, 122);
	inline const FLinearColor Warn = Rgb(240, 163, 94);
	inline const FLinearColor Bad = Rgb(255, 138, 128);
	// Slate's button darkens its tint a lot: these start brighter than the colour meant.
	inline const FLinearColor GoBtn = Rgb(44, 168, 112);
	inline const FLinearColor SecondBtn = Rgb(124, 144, 134);
	inline const FLinearColor PlainBtn = Rgb(58, 88, 72);
	// Flat fills (no button brush): a choice that is off, and under the mouse.
	inline const FLinearColor ChoiceOffHover = Rgb(62, 92, 76);

	/** The main action (START, QUEUE): a flat gold fill with dark text, dim when disabled.
	 *  Its text takes FSlateColor::UseForeground(). */
	inline const FButtonStyle& GoldButton()
	{
		static const FButtonStyle Style = FButtonStyle()
			.SetNormal(FSlateColorBrush(Gold))
			.SetHovered(FSlateColorBrush(Rgb(255, 204, 92)))
			.SetPressed(FSlateColorBrush(Rgb(217, 156, 22)))
			.SetDisabled(FSlateColorBrush(Soft))
			.SetNormalForeground(GreenDeep)
			.SetHoveredForeground(GreenDeep)
			.SetPressedForeground(GreenDeep)
			.SetDisabledForeground(Edge);
		return Style;
	}

	/** Weight: "Regular", "Bold", "Title" (Jost) or "Mono". The fonts are bundled
	 *  (Resources/Fonts); without them, the engine's. */
	inline FSlateFontInfo Font(int32 Size, const TCHAR* Weight = TEXT("Regular"))
	{
		static const TSharedPtr<const FCompositeFont> Team = []() -> TSharedPtr<const FCompositeFont>
		{
			const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("FSDSPlugin"));
			if (!Plugin.IsValid()) return nullptr;
			const FString Dir = FPaths::Combine(Plugin->GetBaseDir(), TEXT("Resources/Fonts"));
			const TSharedRef<FStandaloneCompositeFont> Out = MakeShared<FStandaloneCompositeFont>();
			const TCHAR* const Faces[][2] = {
				{ TEXT("Regular"), TEXT("IBMPlexSans-Regular.ttf") },
				{ TEXT("Bold"), TEXT("IBMPlexSans-SemiBold.ttf") },
				{ TEXT("Title"), TEXT("Jost-SemiBold.ttf") },
				{ TEXT("Mono"), TEXT("IBMPlexMono-Regular.ttf") },
			};
			for (const auto& Face : Faces)
			{
				const FString File = FPaths::Combine(Dir, Face[1]);
				if (!FPaths::FileExists(File)) return nullptr;
				Out->DefaultTypeface.AppendFont(Face[0], File, EFontHinting::Default, EFontLoadingPolicy::LazyLoad);
			}
			return Out;
		}();
		if (Team.IsValid()) return FSlateFontInfo(Team, Size, FName(Weight));
		const bool bTitle = FCString::Strcmp(Weight, TEXT("Title")) == 0;
		return FCoreStyle::GetDefaultFontStyle(bTitle ? TEXT("Bold") : Weight, Size);
	}
}
