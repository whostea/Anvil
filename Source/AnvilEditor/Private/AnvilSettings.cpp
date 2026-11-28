#include "AnvilSettings.h"
#include "Editor.h"
#include "LevelEditorViewport.h"
#include "Settings/LevelEditorViewportSettings.h"
#include "Engine/Texture2D.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionTextureSample.h"
#include "Materials/MaterialExpressionConstant.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "ContentBrowserModule.h"
#include "IContentBrowserSingleton.h"
#include "Materials/MaterialInterface.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace AnvilSettingsLocal
{
	const TCHAR* ConfigSection = TEXT("Anvil.EditorState");
	const TCHAR* GreyboxTexturePackage = TEXT("/Anvil/Dev/T_AnvilGreybox");
	const TCHAR* GreyboxMaterialPackage = TEXT("/Anvil/Dev/M_AnvilGreybox");

	const TArray<float>& ActiveGridSizes()
	{
		const ULevelEditorViewportSettings* Settings = GetDefault<ULevelEditorViewportSettings>();
		return Settings->bUsePowerOf2SnapSize ? Settings->Pow2GridSizes : Settings->DecimalGridSizes;
	}

	int32 FindClosestGridIndex(double WorldUnits)
	{
		const TArray<float>& Sizes = ActiveGridSizes();
		int32 BestIdx = 0;
		double BestDiff = TNumericLimits<double>::Max();
		for (int32 i = 0; i < Sizes.Num(); ++i)
		{
			const double Diff = FMath::Abs(static_cast<double>(Sizes[i]) - WorldUnits);
			if (Diff < BestDiff)
			{
				BestDiff = Diff;
				BestIdx = i;
			}
		}
		return BestIdx;
	}

	/** Hammer / Source 2 style 1 m dev grid: 4x4 checker, tile border, half and quarter lines. BGRA8. */
	void FillGreyboxPixels(TArray<uint8>& OutPixels, int32 Size)
	{
		OutPixels.SetNumUninitialized(Size * Size * 4);
		for (int32 Y = 0; Y < Size; ++Y)
		{
			for (int32 X = 0; X < Size; ++X)
			{
				const int32 CellX = (X * 4) / Size;
				const int32 CellY = (Y * 4) / Size;
				const bool bChecker = ((CellX + CellY) & 1) == 0;
				const uint8 Base = bChecker ? 146 : 134;

				const bool bOuterBorder = (X < 3 || X >= Size - 3 || Y < 3 || Y >= Size - 3);
				const bool bHalfLine = (FMath::Abs(X - Size / 2) <= 1 || FMath::Abs(Y - Size / 2) <= 1);
				const bool bSubLine = ((X % (Size / 4)) == 0 || (Y % (Size / 4)) == 0);
				const bool bFineTick = ((X % (Size / 8)) == 0 && (Y < 10 || Y >= Size - 10)) ||
					((Y % (Size / 8)) == 0 && (X < 10 || X >= Size - 10));

				uint8 R = Base, G = Base, B = static_cast<uint8>(FMath::Min(255, Base + 4));
				if (bOuterBorder)      { R = 88;  G = 92;  B = 98; }
				else if (bHalfLine)    { R = 112; G = 116; B = 122; }
				else if (bSubLine)     { R = 120; G = 124; B = 130; }
				else if (bFineTick)    { R = 165; G = 168; B = 172; }

				const int32 Idx = (Y * Size + X) * 4;
				OutPixels[Idx + 0] = B;
				OutPixels[Idx + 1] = G;
				OutPixels[Idx + 2] = R;
				OutPixels[Idx + 3] = 255;
			}
		}
	}

	void BuildGreyboxGraph(UMaterial* Mat, UTexture2D* Tex)
	{
		Mat->MaterialDomain = MD_Surface;
		Mat->BlendMode = BLEND_Opaque;
		Mat->TwoSided = false;

		UMaterialExpressionTextureSample* TexSample = NewObject<UMaterialExpressionTextureSample>(Mat);
		TexSample->Texture = Tex;
		TexSample->SamplerType = SAMPLERTYPE_Color;
		TexSample->MaterialExpressionEditorX = -400;
		Mat->GetExpressionCollection().AddExpression(TexSample);

		UMaterialExpressionConstant* RoughnessConst = NewObject<UMaterialExpressionConstant>(Mat);
		RoughnessConst->R = 0.78f;
		RoughnessConst->MaterialExpressionEditorX = -200;
		RoughnessConst->MaterialExpressionEditorY = 250;
		Mat->GetExpressionCollection().AddExpression(RoughnessConst);

		UMaterialExpressionConstant* SpecConst = NewObject<UMaterialExpressionConstant>(Mat);
		SpecConst->R = 0.25f;
		SpecConst->MaterialExpressionEditorX = -200;
		SpecConst->MaterialExpressionEditorY = 150;
		Mat->GetExpressionCollection().AddExpression(SpecConst);

		Mat->GetEditorOnlyData()->BaseColor.Connect(0, TexSample);
		Mat->GetEditorOnlyData()->Roughness.Connect(0, RoughnessConst);
		Mat->GetEditorOnlyData()->Specular.Connect(0, SpecConst);

		Mat->PreEditChange(nullptr);
		Mat->PostEditChange();
	}

	bool SaveAsset(UObject* Asset)
	{
		UPackage* Package = Asset->GetOutermost();
		Package->MarkPackageDirty();
		FAssetRegistryModule::AssetCreated(Asset);

		FString Filename;
		if (!FPackageName::TryConvertLongPackageNameToFilename(Package->GetName(), Filename, FPackageName::GetAssetPackageExtension()))
		{
			return false;
		}
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		return UPackage::SavePackage(Package, Asset, *Filename, SaveArgs);
	}
}

FAnvilEditorState& FAnvilEditorState::Get()
{
	static FAnvilEditorState Instance;
	return Instance;
}

// =========================================================================
// Grid
// =========================================================================

double FAnvilEditorState::GetEffectiveGridSize() const
{
	if (GEditor && GetDefault<ULevelEditorViewportSettings>()->GridEnabled)
	{
		return FMath::Max(0.01, static_cast<double>(GEditor->GetGridSize()));
	}
	return FMath::Max(1.0, GridSize);
}

void FAnvilEditorState::SyncGridMode()
{
	if (!GEditor)
	{
		return;
	}
	ULevelEditorViewportSettings* Settings = GetMutableDefault<ULevelEditorViewportSettings>();
	if (Settings->bUsePowerOf2SnapSize != bPowerOfTwoGrid)
	{
		// The two modes index different size tables, so re-pick the entry closest to the size we had.
		const double Previous = static_cast<double>(GEditor->GetGridSize());
		Settings->bUsePowerOf2SnapSize = bPowerOfTwoGrid;
		GEditor->SetGridSize(AnvilSettingsLocal::FindClosestGridIndex(Previous));
	}
	GridSize = static_cast<double>(GEditor->GetGridSize());
}

void FAnvilEditorState::StepGridSize(bool bIncrease)
{
	if (!GEditor)
	{
		return;
	}
	SyncGridMode();
	if (bIncrease)
	{
		GEditor->GridSizeIncrement();
	}
	else
	{
		GEditor->GridSizeDecrement();
	}
	GridSize = static_cast<double>(GEditor->GetGridSize());
	GEditor->RedrawLevelEditingViewports(false);
}

void FAnvilEditorState::SetGridSizeValue(double WorldUnits)
{
	if (!GEditor)
	{
		return;
	}
	SyncGridMode();
	GEditor->SetGridSize(AnvilSettingsLocal::FindClosestGridIndex(WorldUnits));
	GridSize = static_cast<double>(GEditor->GetGridSize());
	GEditor->RedrawLevelEditingViewports(false);
}

FVector FAnvilEditorState::SnapPointToGrid(const FVector& WorldPoint) const
{
	if (!bAbsoluteWorldGridSnap)
	{
		return WorldPoint;
	}
	const double Step = GetEffectiveGridSize();
	if (Step <= KINDA_SMALL_NUMBER)
	{
		return WorldPoint;
	}
	return FVector(
		FMath::GridSnap(WorldPoint.X, Step),
		FMath::GridSnap(WorldPoint.Y, Step),
		FMath::GridSnap(WorldPoint.Z, Step));
}

double FAnvilEditorState::SnapScalarToGrid(double Value) const
{
	const double Step = GetEffectiveGridSize();
	if (Step <= KINDA_SMALL_NUMBER)
	{
		return Value;
	}
	return FMath::GridSnap(Value, Step);
}

// =========================================================================
// Default greybox material
// =========================================================================

UMaterialInterface* FAnvilEditorState::GetActiveOrDefaultMaterial()
{
	if (ActiveMaterial.IsValid())
	{
		return ActiveMaterial.Get();
	}
	return GetDefaultGreyboxMaterial();
}

void FAnvilEditorState::SetActiveMaterial(UMaterialInterface* Material)
{
	ActiveMaterial = Material;
	if (Material)
	{
		RecentMaterials.RemoveAll([Material](const TWeakObjectPtr<UMaterialInterface>& M) { return !M.IsValid() || M.Get() == Material; });
		RecentMaterials.Insert(Material, 0);
		const int32 MaxRecent = 12;
		if (RecentMaterials.Num() > MaxRecent)
		{
			RecentMaterials.SetNum(MaxRecent);
		}
	}
	OnMaterialsChanged.Broadcast();
}

void FAnvilEditorState::SyncActiveMaterialFromContentBrowser()
{
	if (!FModuleManager::Get().IsModuleLoaded("ContentBrowser"))
	{
		return;
	}
	TArray<FAssetData> Selected;
	FModuleManager::GetModuleChecked<FContentBrowserModule>("ContentBrowser").Get().GetSelectedAssets(Selected);

	FSoftObjectPath Current;
	for (const FAssetData& Asset : Selected)
	{
		const UClass* AssetClass = Asset.GetClass();
		if (AssetClass && AssetClass->IsChildOf(UMaterialInterface::StaticClass()))
		{
			Current = Asset.GetSoftObjectPath();
			break;
		}
	}

	if (Current == LastContentBrowserMaterial)
	{
		return;
	}
	LastContentBrowserMaterial = Current;
	if (UMaterialInterface* Material = Cast<UMaterialInterface>(Current.TryLoad()))
	{
		SetActiveMaterial(Material);
	}
}

UMaterialInterface* FAnvilEditorState::GetDefaultGreyboxMaterial()
{
	if (!DefaultGreyboxMaterial.IsValid())
	{
		CreateDefaultGreyboxAssets();
	}
	return DefaultGreyboxMaterial.Get();
}

UTexture2D* FAnvilEditorState::GetDefaultGreyboxTexture()
{
	if (!DefaultGreyboxTexture.IsValid())
	{
		CreateDefaultGreyboxAssets();
	}
	return DefaultGreyboxTexture.Get();
}

void FAnvilEditorState::CreateDefaultGreyboxAssets()
{
	using namespace AnvilSettingsLocal;
	constexpr int32 Size = 512;

	// 1. Already on disk from a previous session?
	const FString TexObjectPath = FString::Printf(TEXT("%s.T_AnvilGreybox"), GreyboxTexturePackage);
	const FString MatObjectPath = FString::Printf(TEXT("%s.M_AnvilGreybox"), GreyboxMaterialPackage);
	if (FPackageName::DoesPackageExist(GreyboxMaterialPackage) && FPackageName::DoesPackageExist(GreyboxTexturePackage))
	{
		UTexture2D* Tex = LoadObject<UTexture2D>(nullptr, *TexObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
		UMaterial* Mat = LoadObject<UMaterial>(nullptr, *MatObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (Tex && Mat)
		{
			DefaultGreyboxTexture.Reset(Tex);
			DefaultGreyboxMaterial.Reset(Mat);
			return;
		}
	}

	TArray<uint8> Pixels;
	FillGreyboxPixels(Pixels, Size);

	// 2. Create real assets in the plugin content folder. A transient material assigned to level actors is
	//    silently nulled when the level is saved, which is how brushes used to come back untextured.
	if (FPackageName::MountPointExists(TEXT("/Anvil/")))
	{
		UPackage* TexPackage = CreatePackage(GreyboxTexturePackage);
		UTexture2D* Tex = NewObject<UTexture2D>(TexPackage, TEXT("T_AnvilGreybox"), RF_Public | RF_Standalone);
		Tex->Source.Init(Size, Size, 1, 1, TSF_BGRA8, Pixels.GetData());
		Tex->SRGB = true;
		Tex->AddressX = TA_Wrap;
		Tex->AddressY = TA_Wrap;
		Tex->LODGroup = TEXTUREGROUP_World;
		Tex->PostEditChange();

		UPackage* MatPackage = CreatePackage(GreyboxMaterialPackage);
		UMaterial* Mat = NewObject<UMaterial>(MatPackage, TEXT("M_AnvilGreybox"), RF_Public | RF_Standalone);
		BuildGreyboxGraph(Mat, Tex);

		const bool bSavedTex = SaveAsset(Tex);
		const bool bSavedMat = SaveAsset(Mat);
		if (!bSavedTex || !bSavedMat)
		{
			UE_LOG(LogTemp, Warning, TEXT("Anvil: could not save the default greybox assets under /Anvil/Dev. They stay in memory and can be saved with Save All."));
		}

		DefaultGreyboxTexture.Reset(Tex);
		DefaultGreyboxMaterial.Reset(Mat);
		return;
	}

	// 3. Last resort (plugin has no content mount): transient assets. Brushes using them lose the material on reload.
	UE_LOG(LogTemp, Warning, TEXT("Anvil: /Anvil/ content mount is missing, using a transient greybox material that will not survive a level save."));
	if (UTexture2D* Tex = UTexture2D::CreateTransient(Size, Size, PF_B8G8R8A8, TEXT("T_AnvilGreyboxGrid")))
	{
		Tex->SRGB = true;
		Tex->AddressX = TA_Wrap;
		Tex->AddressY = TA_Wrap;
		Tex->LODGroup = TEXTUREGROUP_World;
		FTexture2DMipMap& Mip = Tex->GetPlatformData()->Mips[0];
		FMemory::Memcpy(Mip.BulkData.Lock(LOCK_READ_WRITE), Pixels.GetData(), Pixels.Num());
		Mip.BulkData.Unlock();
		Tex->UpdateResource();
		DefaultGreyboxTexture.Reset(Tex);
	}
	if (UMaterial* Mat = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_AnvilGreyboxGrid"), RF_Transient))
	{
		BuildGreyboxGraph(Mat, DefaultGreyboxTexture.Get());
		DefaultGreyboxMaterial.Reset(Mat);
	}
}

// =========================================================================
// Persistence
// =========================================================================

void FAnvilEditorState::LoadConfig()
{
	if (!GConfig)
	{
		return;
	}
	const TCHAR* Sec = AnvilSettingsLocal::ConfigSection;
	const FString& Ini = GEditorPerProjectIni;

	GConfig->GetBool(Sec, TEXT("bHitBackfaces"), bHitBackfaces, Ini);
	GConfig->GetBool(Sec, TEXT("bShowDimensions"), bShowDimensions, Ini);
	GConfig->GetBool(Sec, TEXT("bShowWireframeOverlay"), bShowWireframeOverlay, Ini);
	GConfig->GetBool(Sec, TEXT("bLocalGizmoSpace"), bLocalGizmoSpace, Ini);
	GConfig->GetBool(Sec, TEXT("bTextureLockTranslation"), bTextureLockTranslation, Ini);
	GConfig->GetBool(Sec, TEXT("bTextureLockScale"), bTextureLockScale, Ini);
	GConfig->GetBool(Sec, TEXT("bTextureLockComponentEdits"), bTextureLockComponentEdits, Ini);
	GConfig->GetBool(Sec, TEXT("bPowerOfTwoGrid"), bPowerOfTwoGrid, Ini);
	GConfig->GetBool(Sec, TEXT("bAbsoluteWorldGridSnap"), bAbsoluteWorldGridSnap, Ini);
	GConfig->GetBool(Sec, TEXT("bShadedUnlit"), bShadedUnlit, Ini);
	GConfig->GetBool(Sec, TEXT("bClipCapNewSurfaces"), bClipCapNewSurfaces, Ini);
	GConfig->GetBool(Sec, TEXT("bUVSnapToGrid"), bUVSnapToGrid, Ini);
	GConfig->GetBool(Sec, TEXT("bUVShowGrid"), bUVShowGrid, Ini);

	GConfig->GetFloat(Sec, TEXT("TexelDensityMeters"), TexelDensityMeters, Ini);
	GConfig->GetInt(Sec, TEXT("TexelDensityPixels"), TexelDensityPixels, Ini);
	GConfig->GetInt(Sec, TEXT("LoopCutCount"), LoopCutCount, Ini);
	GConfig->GetFloat(Sec, TEXT("BevelWidth"), BevelWidth, Ini);
	GConfig->GetInt(Sec, TEXT("BevelSegments"), BevelSegments, Ini);
	GConfig->GetFloat(Sec, TEXT("BevelRoundness"), BevelRoundness, Ini);
	GConfig->GetFloat(Sec, TEXT("InsetDistance"), InsetDistance, Ini);
	GConfig->GetInt(Sec, TEXT("SubdivideCutsX"), SubdivideCutsX, Ini);
	GConfig->GetInt(Sec, TEXT("SubdivideCutsY"), SubdivideCutsY, Ini);
	GConfig->GetInt(Sec, TEXT("CylinderSides"), CylinderSides, Ini);
	GConfig->GetInt(Sec, TEXT("StairSteps"), StairSteps, Ini);
	GConfig->GetInt(Sec, TEXT("ArchSegments"), ArchSegments, Ini);
	GConfig->GetInt(Sec, TEXT("UVGridSnapPixels"), UVGridSnapPixels, Ini);

	int32 IntValue = 0;
	if (GConfig->GetInt(Sec, TEXT("PrimitiveType"), IntValue, Ini))
	{
		PrimitiveType = static_cast<EAnvilPrimitiveType>(FMath::Clamp(IntValue, 0, 5));
	}
	if (GConfig->GetInt(Sec, TEXT("ClipKeepMode"), IntValue, Ini))
	{
		ClipKeepMode = static_cast<EAnvilClipKeepMode>(FMath::Clamp(IntValue, 0, 2));
	}
	if (GConfig->GetInt(Sec, TEXT("FollowQuadsSpacing"), IntValue, Ini))
	{
		FollowQuadsSpacing = static_cast<EAnvilFollowQuadsSpacing>(FMath::Clamp(IntValue, 0, 2));
	}

	// Sanitize anything hand-edited in the ini.
	TexelDensityMeters = FMath::Clamp(TexelDensityMeters, 0.1f, 16.0f);
	TexelDensityPixels = FMath::Clamp(TexelDensityPixels, 16, 8192);
	LoopCutCount = FMath::Clamp(LoopCutCount, 1, 16);
	BevelSegments = FMath::Clamp(BevelSegments, 0, 16);
	CylinderSides = FMath::Clamp(CylinderSides, 3, 64);
	StairSteps = FMath::Clamp(StairSteps, 1, 64);
	ArchSegments = FMath::Clamp(ArchSegments, 3, 48);

	GConfig->GetInt(Sec, TEXT("PanelTab"), PanelTab, Ini);
	PanelTab = FMath::Clamp(PanelTab, -1, 4);

	TArray<FString> UsageEntries;
	GConfig->GetArray(Sec, TEXT("CommandUsage"), UsageEntries, Ini);
	CommandUsage.Reset();
	for (const FString& Entry : UsageEntries)
	{
		FString Name, Count;
		if (Entry.Split(TEXT(":"), &Name, &Count))
		{
			CommandUsage.Add(FName(*Name), FMath::Max(0, FCString::Atoi(*Count)));
		}
	}

	FString MaterialPath;
	if (GConfig->GetString(Sec, TEXT("ActiveMaterial"), MaterialPath, Ini) && !MaterialPath.IsEmpty())
	{
		ActiveMaterial = LoadObject<UMaterialInterface>(nullptr, *MaterialPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
	}

	TArray<FString> RecentPaths;
	GConfig->GetArray(Sec, TEXT("RecentMaterials"), RecentPaths, Ini);
	RecentMaterials.Reset();
	for (const FString& Path : RecentPaths)
	{
		if (UMaterialInterface* Recent = LoadObject<UMaterialInterface>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			RecentMaterials.AddUnique(Recent);
		}
	}
}

void FAnvilEditorState::SaveConfig() const
{
	if (!GConfig)
	{
		return;
	}
	const TCHAR* Sec = AnvilSettingsLocal::ConfigSection;
	const FString& Ini = GEditorPerProjectIni;

	GConfig->SetBool(Sec, TEXT("bHitBackfaces"), bHitBackfaces, Ini);
	GConfig->SetBool(Sec, TEXT("bShowDimensions"), bShowDimensions, Ini);
	GConfig->SetBool(Sec, TEXT("bShowWireframeOverlay"), bShowWireframeOverlay, Ini);
	GConfig->SetBool(Sec, TEXT("bLocalGizmoSpace"), bLocalGizmoSpace, Ini);
	GConfig->SetBool(Sec, TEXT("bTextureLockTranslation"), bTextureLockTranslation, Ini);
	GConfig->SetBool(Sec, TEXT("bTextureLockScale"), bTextureLockScale, Ini);
	GConfig->SetBool(Sec, TEXT("bTextureLockComponentEdits"), bTextureLockComponentEdits, Ini);
	GConfig->SetBool(Sec, TEXT("bPowerOfTwoGrid"), bPowerOfTwoGrid, Ini);
	GConfig->SetBool(Sec, TEXT("bAbsoluteWorldGridSnap"), bAbsoluteWorldGridSnap, Ini);
	GConfig->SetBool(Sec, TEXT("bShadedUnlit"), bShadedUnlit, Ini);
	GConfig->SetBool(Sec, TEXT("bClipCapNewSurfaces"), bClipCapNewSurfaces, Ini);
	GConfig->SetBool(Sec, TEXT("bUVSnapToGrid"), bUVSnapToGrid, Ini);
	GConfig->SetBool(Sec, TEXT("bUVShowGrid"), bUVShowGrid, Ini);

	GConfig->SetFloat(Sec, TEXT("TexelDensityMeters"), TexelDensityMeters, Ini);
	GConfig->SetInt(Sec, TEXT("TexelDensityPixels"), TexelDensityPixels, Ini);
	GConfig->SetInt(Sec, TEXT("LoopCutCount"), LoopCutCount, Ini);
	GConfig->SetFloat(Sec, TEXT("BevelWidth"), BevelWidth, Ini);
	GConfig->SetInt(Sec, TEXT("BevelSegments"), BevelSegments, Ini);
	GConfig->SetFloat(Sec, TEXT("BevelRoundness"), BevelRoundness, Ini);
	GConfig->SetFloat(Sec, TEXT("InsetDistance"), InsetDistance, Ini);
	GConfig->SetInt(Sec, TEXT("SubdivideCutsX"), SubdivideCutsX, Ini);
	GConfig->SetInt(Sec, TEXT("SubdivideCutsY"), SubdivideCutsY, Ini);
	GConfig->SetInt(Sec, TEXT("CylinderSides"), CylinderSides, Ini);
	GConfig->SetInt(Sec, TEXT("StairSteps"), StairSteps, Ini);
	GConfig->SetInt(Sec, TEXT("ArchSegments"), ArchSegments, Ini);
	GConfig->SetInt(Sec, TEXT("UVGridSnapPixels"), UVGridSnapPixels, Ini);
	GConfig->SetInt(Sec, TEXT("PrimitiveType"), static_cast<int32>(PrimitiveType), Ini);
	GConfig->SetInt(Sec, TEXT("ClipKeepMode"), static_cast<int32>(ClipKeepMode), Ini);
	GConfig->SetInt(Sec, TEXT("FollowQuadsSpacing"), static_cast<int32>(FollowQuadsSpacing), Ini);

	const UMaterialInterface* Material = ActiveMaterial.Get();
	GConfig->SetString(Sec, TEXT("ActiveMaterial"), Material ? *Material->GetPathName() : TEXT(""), Ini);
	GConfig->SetInt(Sec, TEXT("PanelTab"), PanelTab, Ini);

	TArray<FString> UsageEntries;
	for (const TPair<FName, int32>& Usage : CommandUsage)
	{
		UsageEntries.Add(FString::Printf(TEXT("%s:%d"), *Usage.Key.ToString(), Usage.Value));
	}
	GConfig->SetArray(Sec, TEXT("CommandUsage"), UsageEntries, Ini);

	TArray<FString> RecentPaths;
	for (const TWeakObjectPtr<UMaterialInterface>& Recent : RecentMaterials)
	{
		if (Recent.IsValid())
		{
			RecentPaths.Add(Recent->GetPathName());
		}
	}
	GConfig->SetArray(Sec, TEXT("RecentMaterials"), RecentPaths, Ini);

	GConfig->Flush(false, Ini);
}

void FAnvilEditorState::Shutdown()
{
	DefaultGreyboxMaterial.Reset();
	DefaultGreyboxTexture.Reset();
	ActiveMaterial.Reset();
	RecentMaterials.Reset();
	OnMaterialsChanged.Clear();
}
