#include "AnvilShadedUnlit.h"
#include "SceneView.h"
#include "Engine/BlendableInterface.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionSceneTexture.h"
#include "Materials/MaterialExpressionCameraVectorWS.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Editor.h"
#include "LevelEditorViewport.h"
#include "UnrealClient.h"
#include "SceneInterface.h"
#include "Engine/World.h"
#include "UObject/Package.h"

namespace AnvilShadedUnlitInternal
{
	// True only for a viewport that belongs to one of the level editor's own viewport clients
	// (not the material / static mesh / blueprint editors, which use FEditorViewportClient too).
	static bool IsLevelEditorViewport(const FViewport* Viewport)
	{
		if (!Viewport || !GEditor)
		{
			return false;
		}
		for (const FLevelEditorViewportClient* Client : GEditor->GetLevelViewportClients())
		{
			if (Client && Client->Viewport == Viewport)
			{
				return true;
			}
		}
		return false;
	}
}

FAnvilShadedUnlitViewExtension::FAnvilShadedUnlitViewExtension(const FAutoRegister& AutoRegister)
	: FSceneViewExtensionBase(AutoRegister)
{
}

FAnvilShadedUnlitViewExtension::~FAnvilShadedUnlitViewExtension()
{
	Cleanup();
}

void FAnvilShadedUnlitViewExtension::SetEnabled(bool bInEnabled)
{
	bEnabled = bInEnabled;
	if (bEnabled)
	{
		EnsurePostProcessMaterial();
	}
}

void FAnvilShadedUnlitViewExtension::Cleanup()
{
	bEnabled = false;
	ShadedUnlitMaterial.Reset();
}

bool FAnvilShadedUnlitViewExtension::IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const
{
	if (!bEnabled || !ShadedUnlitMaterial.IsValid())
	{
		return false;
	}

	// Scene-only contexts (thumbnails, scene captures, reflection captures...) have no viewport: never touch those.
	// Every FEditorViewportClient (material editor preview, static mesh editor, ...) gathers extensions with its viewport,
	// so the viewport must explicitly be a LEVEL EDITOR one.
	if (!AnvilShadedUnlitInternal::IsLevelEditorViewport(Context.Viewport))
	{
		return false;
	}

	// Play-In-Editor reuses the level editor viewport: exclude it (and anything else not showing the editor world)
	if (Context.Viewport->IsPlayInEditorViewport())
	{
		return false;
	}
	const UWorld* World = Context.GetWorld();
	return World && World->WorldType == EWorldType::Editor;
}

void FAnvilShadedUnlitViewExtension::SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView)
{
	if (!bEnabled || !ShadedUnlitMaterial.IsValid())
	{
		return;
	}

	// Only affect Editor viewports (never PIE / Game views) and skip wireframe/collision view modes.
	// (IsActiveThisFrame_Internal already restricts this extension to level editor viewports; these are per-view checks.)
	if (InViewFamily.EngineShowFlags.Game)
	{
		return;
	}
	if (InViewFamily.Scene)
	{
		const UWorld* World = InViewFamily.Scene->GetWorld();
		if (!World || World->WorldType != EWorldType::Editor)
		{
			return;
		}
	}
	if (InViewFamily.EngineShowFlags.Wireframe || !InViewFamily.EngineShowFlags.Materials)
	{
		return;
	}
	if (!InViewFamily.EngineShowFlags.PostProcessing || !InViewFamily.EngineShowFlags.PostProcessMaterial)
	{
		return;
	}
	if (InView.bIsSceneCapture || InView.bIsReflectionCapture || InView.bIsPlanarReflection)
	{
		return;
	}

	// SetupView runs after the view has already resolved its post process settings, so adding the material to
	// FinalPostProcessSettings.WeightedBlendables (AddBlendable) is never looked at again and does nothing.
	// OverrideBlendableSettings puts it straight into the list of post process materials the renderer executes.
	if (InView.State)
	{
		ShadedUnlitMaterial->OverrideBlendableSettings(InView, 1.0f);
	}
}

void FAnvilShadedUnlitViewExtension::EnsurePostProcessMaterial()
{
	if (ShadedUnlitMaterial.IsValid())
	{
		return;
	}

	// Unique name: after Cleanup() the previous material can still be alive (pending GC, possibly still referenced by the
	// render thread), and NewObject with an existing name would re-construct the new material on top of it.
	const FName MaterialName = MakeUniqueObjectName(GetTransientPackage(), UMaterial::StaticClass(), TEXT("M_AnvilShadedUnlitPP"));
	UMaterial* Mat = NewObject<UMaterial>(GetTransientPackage(), MaterialName, RF_Transient);
	if (!Mat)
	{
		return;
	}

	Mat->MaterialDomain = MD_PostProcess;
	Mat->BlendableLocation = BL_ReplacingTonemapper;
	Mat->BlendablePriority = 10;

	// SceneTexture: StoredBaseColor (raw GBuffer albedo, independent of scene lighting)
	UMaterialExpressionSceneTexture* BaseColorExpr = NewObject<UMaterialExpressionSceneTexture>(Mat);
	BaseColorExpr->SceneTextureId = PPI_StoredBaseColor;
	BaseColorExpr->bFiltered = false;
	Mat->GetExpressionCollection().AddExpression(BaseColorExpr);

	// SceneTexture: WorldNormal (GBuffer world normal)
	UMaterialExpressionSceneTexture* WorldNormalExpr = NewObject<UMaterialExpressionSceneTexture>(Mat);
	WorldNormalExpr->SceneTextureId = PPI_WorldNormal;
	WorldNormalExpr->bFiltered = false;
	Mat->GetExpressionCollection().AddExpression(WorldNormalExpr);

	// SceneTexture: SceneDepth (used to distinguish sky/background from geometry)
	UMaterialExpressionSceneTexture* DepthExpr = NewObject<UMaterialExpressionSceneTexture>(Mat);
	DepthExpr->SceneTextureId = PPI_SceneDepth;
	DepthExpr->bFiltered = false;
	Mat->GetExpressionCollection().AddExpression(DepthExpr);

	// SceneTexture: PostProcessInput0 (linear scene color for sky/grid passthrough)
	UMaterialExpressionSceneTexture* SceneColorExpr = NewObject<UMaterialExpressionSceneTexture>(Mat);
	SceneColorExpr->SceneTextureId = PPI_PostProcessInput0;
	SceneColorExpr->bFiltered = false;
	Mat->GetExpressionCollection().AddExpression(SceneColorExpr);

	// Camera vector in world space (surface -> camera)
	UMaterialExpressionCameraVectorWS* CamVecExpr = NewObject<UMaterialExpressionCameraVectorWS>(Mat);
	Mat->GetExpressionCollection().AddExpression(CamVecExpr);

	// Custom HLSL shading node (replaces tonemapper => deterministic brightness even with 0 lights in level)
	UMaterialExpressionCustom* CustomExpr = NewObject<UMaterialExpressionCustom>(Mat);
	CustomExpr->OutputType = CMOT_Float3;
	CustomExpr->Description = TEXT("Anvil Shaded Unlit");
	CustomExpr->Code = TEXT(
		"float NLen = length(WorldNormal.xyz);\n"
		"if (SceneDepth.x > 1000000.0 || NLen < 0.01)\n"
		"{\n"
		"    float3 Sky = SceneColor.xyz;\n"
		"    Sky = Sky / (Sky + 1.0);\n"
		"    return pow(saturate(Sky), 1.0 / 2.2);\n"
		"}\n"
		"float3 N = WorldNormal.xyz / NLen;\n"
		"float3 V = normalize(CamVec);\n"
		"// Soft camera-attached key + sky-up hemisphere fill (Hammer / Scythe Shaded Unlit look)\n"
		"float3 KeyDir = normalize(V * 0.72 + float3(0.26, 0.20, 0.56));\n"
		"float NdotK = saturate(dot(N, KeyDir));\n"
		"float NdotUp = N.z * 0.5 + 0.5;\n"
		"float Shade = 0.24 + 0.58 * NdotK + 0.18 * NdotUp;\n"
		"float3 Lit = BaseColor.xyz * Shade;\n"
		"return pow(saturate(Lit), 1.0 / 2.2);\n"
	);

	CustomExpr->Inputs.Reset();
	{
		FCustomInput In; In.InputName = TEXT("BaseColor"); In.Input.Connect(0, BaseColorExpr);
		CustomExpr->Inputs.Add(In);
	}
	{
		FCustomInput In; In.InputName = TEXT("WorldNormal"); In.Input.Connect(0, WorldNormalExpr);
		CustomExpr->Inputs.Add(In);
	}
	{
		FCustomInput In; In.InputName = TEXT("SceneDepth"); In.Input.Connect(0, DepthExpr);
		CustomExpr->Inputs.Add(In);
	}
	{
		FCustomInput In; In.InputName = TEXT("SceneColor"); In.Input.Connect(0, SceneColorExpr);
		CustomExpr->Inputs.Add(In);
	}
	{
		FCustomInput In; In.InputName = TEXT("CamVec"); In.Input.Connect(0, CamVecExpr);
		CustomExpr->Inputs.Add(In);
	}

	Mat->GetExpressionCollection().AddExpression(CustomExpr);
	Mat->GetEditorOnlyData()->EmissiveColor.Connect(0, CustomExpr);

	Mat->PreEditChange(nullptr);
	Mat->PostEditChange();

	ShadedUnlitMaterial.Reset(Mat);
}
