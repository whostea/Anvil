#include "AnvilStyle.h"

#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "Styling/SlateStyleRegistry.h"
#include "Styling/SlateTypes.h"

TSharedPtr<FSlateStyleSet> FAnvilStyle::StyleSet;

FName FAnvilStyle::GetStyleSetName()
{
	static const FName Name(TEXT("AnvilStyle"));
	return Name;
}

void FAnvilStyle::Initialize()
{
	if (StyleSet.IsValid())
	{
		return;
	}

	StyleSet = MakeShared<FSlateStyleSet>(GetStyleSetName());
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("Anvil"));
	if (Plugin.IsValid())
	{
		StyleSet->SetContentRoot(Plugin->GetBaseDir() / TEXT("Resources"));
	}

	// One brush per SVG in Resources/Icons. Files named after a command become that command's icon;
	// the few that are not commands (mode icon, panel tabs) are reachable as "Anvil.<FileName>".
	const FString IconDir = StyleSet->RootToContentDir(TEXT("Icons"));
	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *(IconDir / TEXT("*.svg")), true, false);

	const FVector2D Icon16(16.0, 16.0);
	const FVector2D Icon20(20.0, 20.0);
	for (const FString& File : Files)
	{
		const FString Name = FPaths::GetBaseFilename(File);
		const FString FullPath = IconDir / File;
		StyleSet->Set(*FString::Printf(TEXT("AnvilEditor.%s"), *Name), new FSlateVectorImageBrush(FullPath, Icon20));
		StyleSet->Set(*FString::Printf(TEXT("AnvilEditor.%s.Small"), *Name), new FSlateVectorImageBrush(FullPath, Icon16));
		StyleSet->Set(*FString::Printf(TEXT("Anvil.%s"), *Name), new FSlateVectorImageBrush(FullPath, Icon20));
	}

	FSlateStyleRegistry::RegisterSlateStyle(*StyleSet);
}

void FAnvilStyle::Shutdown()
{
	if (StyleSet.IsValid())
	{
		FSlateStyleRegistry::UnRegisterSlateStyle(*StyleSet);
		StyleSet.Reset();
	}
}

const ISlateStyle& FAnvilStyle::Get()
{
	check(StyleSet.IsValid());
	return *StyleSet;
}

const FSlateBrush* FAnvilStyle::GetBrush(FName Name)
{
	return StyleSet.IsValid() ? StyleSet->GetBrush(Name) : nullptr;
}
