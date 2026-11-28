#include "AnvilEditorModule.h"
#include "AnvilEditorMode.h"
#include "AnvilEditorCommands.h"
#include "AnvilShadedUnlit.h"
#include "AnvilSettings.h"
#include "AnvilStyle.h"
#include "AnvilMeshActor.h"
#include "AnvilViewportUtils.h"
#include "SAnvilFastTextureWindow.h"

#include "AssetRegistry/AssetData.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "EngineUtils.h"
#include "Materials/MaterialInterface.h"

#include "Editor.h"
#include "EditorModeManager.h"
#include "LevelEditorViewport.h"
#include "ToolMenus.h"
#include "Framework/Docking/TabManager.h"
#include "Widgets/Docking/SDockTab.h"
#include "Modules/ModuleManager.h"
#include "Styling/AppStyle.h"

#define LOCTEXT_NAMESPACE "AnvilEditorModule"

const FName FAnvilEditorModule::FastTextureTabName = TEXT("AnvilFastTextureTool");

FAnvilEditorModule& FAnvilEditorModule::Get()
{
	return FModuleManager::LoadModuleChecked<FAnvilEditorModule>("AnvilEditor");
}

void FAnvilEditorModule::StartupModule()
{
	// The style must exist before the commands: they look their icons up in it.
	FAnvilStyle::Initialize();
	FAnvilEditorCommands::Register();
	FAnvilEditorState::Get().LoadConfig();

	// Brushes turn into static meshes on their own shortly after the user stops editing them...
	StaticMeshTickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this, &FAnvilEditorModule::TickStaticMeshBuilds), 0.2f);
	// ...and all of them are up to date before a play session copies the level.
	PreBeginPIEHandle = FEditorDelegates::PreBeginPIE.AddLambda([](const bool)
	{
		AAnvilMeshActor::FlushAllStaticMeshes(nullptr);
	});
	AssetDragStartedHandle = FEditorDelegates::OnAssetDragStarted.AddRaw(this, &FAnvilEditorModule::OnAssetDragStarted);
	ApplyObjectToActorHandle = FEditorDelegates::OnApplyObjectToActor.AddRaw(this, &FAnvilEditorModule::OnApplyObjectToActor);

	UToolMenus::RegisterStartupCallback(FSimpleMulticastDelegate::FDelegate::CreateRaw(this, &FAnvilEditorModule::RegisterMenus));

	// The Shaded Unlit view extension is created on first use: the module loads before GEngine exists
	// (so that commandlets such as AnvilSelfTest can find its classes).

	// Register dockable Fast Texture 2D UV Editor Nomad Tab
	FGlobalTabmanager::Get()->RegisterNomadTabSpawner(
		FastTextureTabName,
		FOnSpawnTab::CreateRaw(this, &FAnvilEditorModule::SpawnFastTextureTab))
		.SetDisplayName(LOCTEXT("FastTextureTabTitle", "Anvil Fast Texture Tool"))
		.SetTooltipText(LOCTEXT("FastTextureTabTip", "Interactive 2D UV Editor with Square and Follow Quads unwrapping"))
		.SetMenuType(ETabSpawnerMenuType::Hidden)
		.SetIcon(FSlateIcon(FAnvilStyle::GetStyleSetName(), "AnvilEditor.ActionOpenFastTexture.Small"));
}

void FAnvilEditorModule::ShutdownModule()
{
	UToolMenus::UnRegisterStartupCallback(this);
	UToolMenus::UnregisterOwner(this);

	FTSTicker::GetCoreTicker().RemoveTicker(StaticMeshTickHandle);
	FEditorDelegates::PreBeginPIE.Remove(PreBeginPIEHandle);
	FEditorDelegates::OnAssetDragStarted.Remove(AssetDragStartedHandle);
	FEditorDelegates::OnApplyObjectToActor.Remove(ApplyObjectToActorHandle);

	FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(FastTextureTabName);
	FAnvilEditorState::Get().SaveConfig();

	if (ShadedUnlitExtension.IsValid())
	{
		ShadedUnlitExtension->Cleanup();
		ShadedUnlitExtension.Reset();
	}

	FAnvilEditorState::Get().Shutdown();
	FAnvilEditorCommands::Unregister();
	FAnvilStyle::Shutdown();
}

// =========================================================================
// Static mesh upkeep
// =========================================================================

bool FAnvilEditorModule::TickStaticMeshBuilds(float DeltaTime)
{
	if (GEditor && !GIsSavingPackage && !IsGarbageCollecting())
	{
		const UAnvilEditorMode* Mode = UAnvilEditorMode::GetActiveMode();
		AAnvilMeshActor::TickStaticMeshBuilds([Mode](const AAnvilMeshActor& Actor)
		{
			return Mode && Mode->IsBrushBeingEdited(&Actor);
		});
	}
	return true;
}

// =========================================================================
// Material drag & drop
// =========================================================================

void FAnvilEditorModule::OnAssetDragStarted(const TArray<FAssetData>& Assets, UActorFactory* Factory)
{
	MaterialsBeforeDrag.Reset();

	bool bDraggingMaterial = false;
	for (const FAssetData& Asset : Assets)
	{
		const UClass* AssetClass = Asset.GetClass();
		bDraggingMaterial |= AssetClass && AssetClass->IsChildOf(UMaterialInterface::StaticClass());
	}
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!bDraggingMaterial || !World)
	{
		return;
	}

	for (TActorIterator<AAnvilMeshActor> It(World); It; ++It)
	{
		if (const UDynamicMeshComponent* Comp = It->GetDynamicMeshComponent())
		{
			TArray<TWeakObjectPtr<UMaterialInterface>>& Slots = MaterialsBeforeDrag.Add(*It);
			for (int32 i = 0; i < Comp->GetNumMaterials(); ++i)
			{
				Slots.Add(Comp->GetMaterial(i));
			}
		}
	}
}

void FAnvilEditorModule::OnApplyObjectToActor(UObject* Object, AActor* Actor)
{
	UMaterialInterface* Material = Cast<UMaterialInterface>(Object);
	AAnvilMeshActor* Brush = Cast<AAnvilMeshActor>(Actor);
	if (!Material || !Brush || !Brush->GetAnvilMesh())
	{
		return;
	}

	// The engine has just replaced a whole material slot on both components (every face using that slot changed).
	// Put the slots back, then assign the material to the faces the user actually dropped it on.
	if (const TArray<TWeakObjectPtr<UMaterialInterface>>* Slots = MaterialsBeforeDrag.Find(Brush))
	{
		if (UDynamicMeshComponent* Comp = Brush->GetDynamicMeshComponent())
		{
			for (int32 i = 0; i < Slots->Num(); ++i)
			{
				Comp->SetMaterial(i, (*Slots)[i].Get());
			}
		}
	}
	if (UStaticMeshComponent* StaticComp = Brush->GetAnvilStaticMeshComponent())
	{
		StaticComp->EmptyOverrideMaterials();
	}

	// Face under the cursor, in whichever level viewport the cursor is over.
	int32 HitGroup = INDEX_NONE;
	if (GEditor)
	{
		for (FLevelEditorViewportClient* Client : GEditor->GetLevelViewportClients())
		{
			if (!Client || !Client->Viewport)
			{
				continue;
			}
			const int32 X = Client->Viewport->GetMouseX();
			const int32 Y = Client->Viewport->GetMouseY();
			const FIntPoint Size = Client->Viewport->GetSizeXY();
			if (X < 0 || Y < 0 || X >= Size.X || Y >= Size.Y)
			{
				continue;
			}
			const FAnvilViewRay Ray(Client, X, Y);
			if (!Ray.IsValid())
			{
				continue;
			}
			const FAnvilFaceHit Hit = AnvilViewport::PickFaceInWorld(Brush->GetWorld(), Ray.ToRay(), false);
			if (Hit.IsValid() && Hit.Actor == Brush)
			{
				HitGroup = Hit.GroupID;
				break;
			}
		}
	}

	UAnvilEditorMode::PaintMaterial(Brush, HitGroup, Material);
}

void FAnvilEditorModule::RegisterMenus()
{
	// Object mode keeps the regular actor context menu; while Anvil mode is active it gains an "Anvil" section
	// with the brush-level actions (the element modes use Anvil's own right-click menu instead).
	FToolMenuOwnerScoped OwnerScoped(this);
	UToolMenu* Menu = UToolMenus::Get()->ExtendMenu("LevelEditor.ActorContextMenu");
	if (!Menu)
	{
		return;
	}

	Menu->AddDynamicSection("AnvilDynamic", FNewToolMenuDelegate::CreateLambda([](UToolMenu* InMenu)
	{
		UAnvilEditorMode* Mode = Cast<UAnvilEditorMode>(GLevelEditorModeTools().GetActiveScriptableMode(UAnvilEditorMode::EM_AnvilEditorModeId));
		if (!Mode || !Mode->GetCommandList().IsValid())
		{
			return;
		}
		const TSharedPtr<FUICommandList> List = Mode->GetCommandList();
		const FAnvilEditorCommands& C = FAnvilEditorCommands::Get();

		FToolMenuSection& Section = InMenu->AddSection("Anvil", LOCTEXT("AnvilActorSection", "Anvil"), FToolMenuInsert(NAME_None, EToolMenuInsertType::First));
		Section.AddMenuEntryWithCommandList(C.ModeVertex, List, LOCTEXT("EditVertices", "Edit Vertices"));
		Section.AddMenuEntryWithCommandList(C.ModeEdge, List, LOCTEXT("EditEdges", "Edit Edges"));
		Section.AddMenuEntryWithCommandList(C.ModeFace, List, LOCTEXT("EditFaces", "Edit Faces"));
		Section.AddMenuEntryWithCommandList(C.ToolClipPlane, List);
		Section.AddMenuEntryWithCommandList(C.ToolBlockCreate, List);
		Section.AddMenuEntryWithCommandList(C.ActionMergeActors, List);
		Section.AddMenuEntryWithCommandList(C.ActionSeparateIslands, List);
		Section.AddMenuEntryWithCommandList(C.ActionApplyMaterial, List);
		Section.AddMenuEntryWithCommandList(C.ActionConvertStaticMesh, List);
	}));
}

void FAnvilEditorModule::SetShadedUnlitEnabled(bool bEnabled)
{
	if (!ShadedUnlitExtension.IsValid() && bEnabled && GEngine)
	{
		ShadedUnlitExtension = FSceneViewExtensions::NewExtension<FAnvilShadedUnlitViewExtension>();
	}
	if (ShadedUnlitExtension.IsValid())
	{
		ShadedUnlitExtension->SetEnabled(bEnabled);
	}

	// Ensure editor viewport uses Lit GBuffer pass so StoredBaseColor & WorldNormal are populated
	if (bEnabled && GCurrentLevelEditingViewportClient)
	{
		if (GCurrentLevelEditingViewportClient->GetViewMode() == VMI_Unlit)
		{
			GCurrentLevelEditingViewportClient->SetViewMode(VMI_Lit);
		}
		GCurrentLevelEditingViewportClient->Invalidate();
	}
	else if (GEditor)
	{
		GEditor->RedrawLevelEditingViewports(true);
	}
}

bool FAnvilEditorModule::IsShadedUnlitEnabled() const
{
	return ShadedUnlitExtension.IsValid() && ShadedUnlitExtension->IsEnabled();
}

void FAnvilEditorModule::OpenFastTextureWindow()
{
	FGlobalTabmanager::Get()->TryInvokeTab(FastTextureTabName);
	NotifyFastTextureSelectionChanged();
}

void FAnvilEditorModule::NotifyFastTextureSelectionChanged()
{
	if (TSharedPtr<SAnvilFastTextureWindow> Widget = FastTextureWidget.Pin())
	{
		Widget->RefreshSelection(false);
	}
}

TSharedRef<SDockTab> FAnvilEditorModule::SpawnFastTextureTab(const FSpawnTabArgs& Args)
{
	TSharedRef<SAnvilFastTextureWindow> Window = SNew(SAnvilFastTextureWindow);
	FastTextureWidget = Window;

	return SNew(SDockTab)
		.TabRole(ETabRole::NomadTab)
		.Label(LOCTEXT("FastTextureTabLabel", "Anvil Fast Texture Tool"))
		[
			Window
		];
}

IMPLEMENT_MODULE(FAnvilEditorModule, AnvilEditor)

#undef LOCTEXT_NAMESPACE
