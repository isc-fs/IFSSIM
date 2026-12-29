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
 * The sim menu's style, the benchweb's in near black (IFS-DV-BENCHWEB's app.css). Jost
 * SemiBold titles, IBM Plex Sans text, IBM Plex Mono labels; green RAL 6005 in the top bar,
 * a brighter green for the main button, gold RAL 1003 as an accent only. Change a colour or
 * a font here, not in a page.
 */
namespace FSDSTheme
{
	inline FLinearColor Rgb(uint8 R, uint8 G, uint8 B) { return FLinearColor::FromSRGBColor(FColor(R, G, B)); }

	inline const FLinearColor Green = Rgb(6, 66, 41);
	inline const FLinearColor GreenDeep = Rgb(2, 40, 25);
	inline const FLinearColor Gold = Rgb(255, 184, 29);
	inline const FLinearColor Ground = Rgb(14, 17, 16);
	inline const FLinearColor Card = Rgb(23, 27, 25);
	inline const FLinearColor Soft = Rgb(30, 35, 33);
	inline const FLinearColor Line = Rgb(46, 53, 50);
	inline const FLinearColor Edge = Rgb(125, 138, 130);
	inline const FLinearColor Ink = Rgb(239, 236, 229);
	inline const FLinearColor Muted = Rgb(169, 166, 157);
	inline const FLinearColor Link = Rgb(159, 211, 184);
	inline const FLinearColor Good = Rgb(92, 203, 122);
	inline const FLinearColor Warn = Rgb(240, 163, 94);
	inline const FLinearColor Bad = Rgb(255, 138, 128);
	// Button fills: used with FlatButton(), so they show as they are.
	inline const FLinearColor GoBtn = Rgb(30, 107, 73);
	inline const FLinearColor SecondBtn = Line;
	inline const FLinearColor PlainBtn = Line;
	inline const FLinearColor ChoiceOffHover = Soft;

	/** A flat fill that takes the button's ButtonColorAndOpacity as it is (Slate's own button
	 *  darkens it): lighter under the mouse, faded when disabled. */
	inline const FButtonStyle& FlatButton()
	{
		static const FButtonStyle Style = FButtonStyle()
			.SetNormal(FSlateColorBrush(FLinearColor::White))
			.SetHovered(FSlateColorBrush(FLinearColor(1.5f, 1.5f, 1.5f, 1.f)))
			.SetPressed(FSlateColorBrush(FLinearColor(0.8f, 0.8f, 0.8f, 1.f)))
			.SetDisabled(FSlateColorBrush(FLinearColor(1.f, 1.f, 1.f, 0.4f)));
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
