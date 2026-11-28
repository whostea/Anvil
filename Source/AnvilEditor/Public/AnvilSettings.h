#pragma once

#include "CoreMinimal.h"
#include "UObject/WeakObjectPtr.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/SoftObjectPath.h"
#include "Delegates/Delegate.h"

class UMaterialInterface;
class UMaterial;
class UTexture2D;

enum class EAnvilSelectMode : uint8
{
	Object = 0,
	Vertex = 1,
	Edge = 2,
	Face = 3
};

enum class EAnvilActiveTool : uint8
{
	Select = 0,
	BlockCreate = 1,
	LoopCut = 2,
	KnifeCut = 3,
	ClipPlane = 4,
	Bevel = 5,
	Inset = 6
};

enum class EAnvilPrimitiveType : uint8
{
	Box = 0,
	Cylinder = 1,
	Stairs = 2,
	Wedge = 3,
	Arch = 4,
	Sphere = 5
};

enum class EAnvilClipKeepMode : uint8
{
	Front = 0,
	Back = 1,
	Both = 2
};

enum class EAnvilUnwrapMode : uint8
{
	UseExisting = 0,
	Conforming = 1,
	Square = 2,
	FollowQuads = 3,
	Planar = 4
};

enum class EAnvilFollowQuadsSpacing : uint8
{
	Length = 0,
	Even = 1,
	LengthAvg = 2
};

/**
 * Shared state and settings for Anvil Level Editor (mode, toolbar, tools, and Fast Texture UV window).
 */
class ANVILEDITOR_API FAnvilEditorState
{
public:
	static FAnvilEditorState& Get();

	// Selection & Active Tool
	EAnvilSelectMode SelectMode = EAnvilSelectMode::Face;
	EAnvilActiveTool ActiveTool = EAnvilActiveTool::Select;
	EAnvilPrimitiveType PrimitiveType = EAnvilPrimitiveType::Box;

	// Selection options
	bool bHitBackfaces = false;
	bool bShowDimensions = true;
	bool bShowWireframeOverlay = true;
	bool bLocalGizmoSpace = false;

	// Texture Locks
	bool bTextureLockTranslation = true;
	bool bTextureLockScale = false;
	bool bTextureLockComponentEdits = true;

	// Grid options
	bool bPowerOfTwoGrid = true;
	bool bAbsoluteWorldGridSnap = true;
	double GridSize = 16.0;

	// View options
	bool bShadedUnlit = false;

	// Texel Density: TexelDensityMeters meters = TexelDensityPixels pixels (default: 1 m = 256 px)
	// For a standard 1024 px tile (or normalized 1m tile), WorldUnitsPerUVTile = TexelDensityMeters * 100.0 * (ReferenceTextureSize / TexelDensityPixels)
	// In level design convention (1m = 256px on a 256px base tile => 1 UV unit = 100 cm = 1 m; 512px => 1 UV unit = 50 cm)
	float TexelDensityMeters = 1.0f;
	int32 TexelDensityPixels = 256;
	int32 ReferenceTextureResolution = 256;

	// Returns how many Unreal Units (cm) correspond to 1.0 UV tile at current Texel Density
	double GetUnitsPerUVTile() const
	{
		const double SafeMeters = FMath::Max(0.01, static_cast<double>(TexelDensityMeters));
		const double SafePx = FMath::Max(16.0, static_cast<double>(TexelDensityPixels));
		const double RefPx = FMath::Max(16.0, static_cast<double>(ReferenceTextureResolution));
		// At 1m = 256px with 256px base: 100cm per UV tile. Higher px/m => smaller cm per UV tile (higher resolution).
		return (SafeMeters * 100.0) * (RefPx / SafePx);
	}

	// Tool parameters
	int32 LoopCutCount = 1;
	float BevelWidth = 8.0f;
	int32 BevelSegments = 1;
	float BevelRoundness = 1.0f;
	float InsetDistance = 16.0f;
	int32 SubdivideCutsX = 1;
	int32 SubdivideCutsY = 1;
	int32 CylinderSides = 16;
	int32 StairSteps = 8;
	int32 ArchSegments = 8;
	EAnvilClipKeepMode ClipKeepMode = EAnvilClipKeepMode::Both;
	bool bClipCapNewSurfaces = true;

	// Fast Texture UV Editor state
	EAnvilUnwrapMode UnwrapMode = EAnvilUnwrapMode::UseExisting;
	EAnvilFollowQuadsSpacing FollowQuadsSpacing = EAnvilFollowQuadsSpacing::Length;
	int32 UVGridSnapPixels = 64;
	bool bUVSnapToGrid = true;
	bool bUVShowGrid = true;

	// Active material + default procedural greybox dev material
	TWeakObjectPtr<UMaterialInterface> ActiveMaterial;
	/** Recently used materials, newest first (the palette in the Texture tab). */
	TArray<TWeakObjectPtr<UMaterialInterface>> RecentMaterials;
	/** Make Material the active one and move it to the front of the recent list. */
	void SetActiveMaterial(UMaterialInterface* Material);
	/**
	 * If the material selected in the Content Browser changed since the last call, make it the active one.
	 * This is what lets "select faces, click a material in the Content Browser, press T" work without touching the panel.
	 */
	void SyncActiveMaterialFromContentBrowser();
	/** Fired when the active material or the recent list changes. */
	FSimpleMulticastDelegate OnMaterialsChanged;

	/** Category open in the viewport panel (0 Smart, 1 Create, 2 Tools, 3 Mesh, 4 Texture; -1 = panel collapsed). */
	int32 PanelTab = 0;

	/** How many times each command was run, by command name. Orders the quick toolbar in the viewport. */
	TMap<FName, int32> CommandUsage;
	void NoteCommandUsed(FName CommandName) { ++CommandUsage.FindOrAdd(CommandName); }
	int32 GetCommandUsage(FName CommandName) const { return CommandUsage.FindRef(CommandName); }
	UMaterialInterface* GetActiveOrDefaultMaterial();
	UMaterialInterface* GetDefaultGreyboxMaterial();
	UTexture2D* GetDefaultGreyboxTexture();

	// Grid helpers (the editor's own position grid is the source of truth; GridSize is the fallback when it is disabled)
	double GetEffectiveGridSize() const;
	void StepGridSize(bool bIncrease);
	/** Select the editor grid entry closest to WorldUnits. */
	void SetGridSizeValue(double WorldUnits);
	/** Push bPowerOfTwoGrid into the editor viewport settings, keeping the closest grid size. */
	void SyncGridMode();
	FVector SnapPointToGrid(const FVector& WorldPoint) const;
	double SnapScalarToGrid(double Value) const;

	// Persist tool settings between editor sessions (EditorPerProjectUserSettings.ini, section [Anvil.EditorState])
	void LoadConfig();
	void SaveConfig() const;

	// Release UObject references on module shutdown
	void Shutdown();

private:
	FAnvilEditorState() = default;
	void CreateDefaultGreyboxAssets();

	// Saved under /Anvil/Dev so levels can keep referencing them (a transient material is dropped on level save).
	TStrongObjectPtr<UTexture2D> DefaultGreyboxTexture;
	TStrongObjectPtr<UMaterial> DefaultGreyboxMaterial;
	/** Content Browser material seen by the last SyncActiveMaterialFromContentBrowser. */
	FSoftObjectPath LastContentBrowserMaterial;
};
