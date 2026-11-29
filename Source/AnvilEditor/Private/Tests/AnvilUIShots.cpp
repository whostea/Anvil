// "Anvil.UIShots <folder>" console command: walks the Anvil UI through its states and saves a PNG of the whole
// editor window after each one, so the panel, the icons and the viewport modes can be reviewed without clicking.
//
//   UnrealEditor.exe <project> -unattended -ExecCmds="Anvil.UIShots C:/Temp/AnvilShots"
//
// The editor quits by itself after the last shot.

#include "AnvilEditorMode.h"
#include "AnvilEditorCommands.h"
#include "AnvilEditorModule.h"
#include "AnvilMeshActor.h"
#include "AnvilSettings.h"
#include "AnvilTool.h"

#include "AssetCompilingManager.h"
#include "Containers/Ticker.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "PlayInEditorDataTypes.h"
#include "StaticMeshResources.h"
#include "EditorModeManager.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Commands/UICommandList.h"
#include "Framework/Docking/TabManager.h"
#include "GroupTopology.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "ImageUtils.h"
#include "LevelEditorViewport.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "ShaderCompiler.h"
#include "Widgets/SWindow.h"
#include "SAnvilFastTextureWindow.h"
#include "Widgets/Docking/SDockTab.h"

DEFINE_LOG_CATEGORY_STATIC(LogAnvilUIShots, Log, All);

namespace AnvilUIShots
{
	struct FStep
	{
		FString ShotName;             // empty = no screenshot, just run Action
		TFunction<void()> Action;
	};

	TArray<FStep> Steps;
	int32 StepIndex = 0;
	int32 FramesToWait = 0;
	bool bActionDone = false;
	FString OutputDir;
	TArray<TWeakObjectPtr<AAnvilMeshActor>> Brushes;
	// The walk-through paints materials and switches tabs; the user's saved Anvil settings must survive it.
	TWeakObjectPtr<UMaterialInterface> SavedActiveMaterial;
	TArray<TWeakObjectPtr<UMaterialInterface>> SavedRecentMaterials;
	int32 SavedPanelTab = 0;
	TMap<FName, int32> SavedCommandUsage;
	bool bSavedShadedUnlit = false;

	UAnvilEditorMode* Mode()
	{
		return UAnvilEditorMode::GetActiveMode();
	}

	void Redraw()
	{
		if (GEditor)
		{
			GEditor->RedrawLevelEditingViewports(true);
		}
	}

	void SaveShot(const FString& Name)
	{
		// The UV editor shot is of its own (floating) window.
		TSharedPtr<SWindow> Window = FGlobalTabmanager::Get()->GetRootWindow();
		if (Name.Contains(TEXT("uv_editor")))
		{
			if (const TSharedPtr<SAnvilFastTextureWindow> UVWidget = FAnvilEditorModule::Get().GetFastTextureWidget())
			{
				Window = FSlateApplication::Get().FindWidgetWindow(UVWidget.ToSharedRef());
			}
		}
		if (!Window.IsValid())
		{
			UE_LOG(LogAnvilUIShots, Error, TEXT("no root window"));
			return;
		}
		TArray<FColor> Pixels;
		FIntVector Size;
		if (!FSlateApplication::Get().TakeScreenshot(Window.ToSharedRef(), Pixels, Size) || Pixels.Num() == 0)
		{
			UE_LOG(LogAnvilUIShots, Error, TEXT("screenshot failed: %s"), *Name);
			return;
		}
		for (FColor& Pixel : Pixels)
		{
			Pixel.A = 255;
		}
		TArray64<uint8> Png;
		FImageUtils::PNGCompressImageArray(Size.X, Size.Y, TArrayView64<const FColor>(Pixels.GetData(), Pixels.Num()), Png);
		const FString Path = OutputDir / (Name + TEXT(".png"));
		FFileHelper::SaveArrayToFile(Png, *Path);
		UE_LOG(LogAnvilUIShots, Display, TEXT("saved %s (%dx%d)"), *Path, Size.X, Size.Y);
	}

	bool IsBusy()
	{
		return (GShaderCompilingManager && GShaderCompilingManager->IsCompiling()) || FAssetCompilingManager::Get().GetNumRemainingAssets() > 0;
	}

	bool Tick(float)
	{
		if (StepIndex >= Steps.Num())
		{
			FAnvilEditorState& State = FAnvilEditorState::Get();
			State.ActiveMaterial = SavedActiveMaterial;
			State.RecentMaterials = SavedRecentMaterials;
			State.PanelTab = SavedPanelTab;
			State.CommandUsage = SavedCommandUsage;
			State.bShadedUnlit = bSavedShadedUnlit;
			State.SaveConfig();
			FPlatformMisc::RequestExit(false);
			return false;
		}

		const FStep& Step = Steps[StepIndex];
		if (!bActionDone)
		{
			if (Step.Action)
			{
				Step.Action();
			}
			bActionDone = true;
			FramesToWait = 25;
			Redraw();
			return true;
		}

		// Let shaders / static meshes finish and the window repaint a few times before capturing.
		if (IsBusy())
		{
			FramesToWait = 15;
			Redraw();
			return true;
		}
		if (--FramesToWait > 0)
		{
			Redraw();
			return true;
		}

		if (!Step.ShotName.IsEmpty())
		{
			SaveShot(Step.ShotName);
		}
		++StepIndex;
		bActionDone = false;
		return true;
	}

	void BuildSteps()
	{
		FAnvilEditorState& State = FAnvilEditorState::Get();

		Steps.Add({ TEXT(""), [&State]()
		{
			GLevelEditorModeTools().ActivateMode(UAnvilEditorMode::EM_AnvilEditorModeId);
			UAnvilEditorMode* M = Mode();
			if (!M)
			{
				return;
			}
			State.bShowDimensions = true;
			State.bShowWireframeOverlay = true;
			FAnvilEditorModule::Get().SetShadedUnlitEnabled(false);

			Brushes.Add(M->SpawnPrimitiveAt(EAnvilPrimitiveType::Stairs, FVector(-420, 0, 0), FVector(256, 192, 128)));
			Brushes.Add(M->SpawnPrimitiveAt(EAnvilPrimitiveType::Arch, FVector(420, 0, 0), FVector(64, 256, 192)));
			Brushes.Add(M->SpawnPrimitiveAt(EAnvilPrimitiveType::Box, FVector(0, 0, 0), FVector(256, 256, 128)));

			if (GCurrentLevelEditingViewportClient)
			{
				GCurrentLevelEditingViewportClient->SetViewLocation(FVector(-620, -760, 520));
				GCurrentLevelEditingViewportClient->SetViewRotation(FRotator(-28, 52, 0));
			}
		} });

		Steps.Add({ TEXT("01_object_create_tab"), [&State]()
		{
			State.PanelTab = 1;
			if (UAnvilEditorMode* M = Mode())
			{
				M->SetSelectMode(EAnvilSelectMode::Object);
			}
		} });

		Steps.Add({ TEXT("02_faces_tools_tab"), [&State]()
		{
			State.PanelTab = 0;
			UAnvilEditorMode* M = Mode();
			AAnvilMeshActor* Box = Brushes.IsValidIndex(2) ? Brushes[2].Get() : nullptr;
			if (M && Box)
			{
				M->SetSelectMode(EAnvilSelectMode::Face);
				const UE::Geometry::FGroupTopology& Topo = Box->GetGroupTopology();
				TArray<int32> Faces;
				for (int32 i = 0; i < FMath::Min(3, Topo.Groups.Num()); ++i)
				{
					Faces.Add(Topo.Groups[i * 2 % Topo.Groups.Num()].GroupID);
				}
				M->SetFaceSelection(Faces);
			}
		} });

		Steps.Add({ TEXT("03_faces_texture_tab"), [&State]()
		{
			State.PanelTab = 4;
			UAnvilEditorMode* M = Mode();
			AAnvilMeshActor* Box = Brushes.IsValidIndex(2) ? Brushes[2].Get() : nullptr;
			if (M && Box)
			{
				// Paint the selected faces with two engine materials so the recent palette has content.
				for (const TCHAR* Path : { TEXT("/Engine/EngineMaterials/WorldGridMaterial.WorldGridMaterial"), TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial") })
				{
					if (UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, Path))
					{
						UAnvilEditorMode::PaintMaterial(Box, INDEX_NONE, Material);
					}
				}
			}
		} });

		Steps.Add({ TEXT(""), []()
		{
			FAnvilEditorModule::Get().OpenFastTextureWindow();
		} });
		Steps.Add({ TEXT(""), []() {} });
		Steps.Add({ TEXT("03b_uv_editor"), []() {} });

		Steps.Add({ TEXT(""), []()
		{
			if (const TSharedPtr<SDockTab> UVTab = FGlobalTabmanager::Get()->FindExistingLiveTab(FAnvilEditorModule::FastTextureTabName))
			{
				UVTab->RequestCloseTab();
			}
		} });
		Steps.Add({ TEXT(""), []() {} });

		Steps.Add({ TEXT("04_edges_mesh_tab"), [&State]()
		{
			State.PanelTab = 3;
			if (UAnvilEditorMode* M = Mode())
			{
				M->SetSelectMode(EAnvilSelectMode::Edge);
				M->SelectLoopAction();
			}
		} });

		Steps.Add({ TEXT("05_context_menu_tool"), [&State]()
		{
			if (UAnvilEditorMode* M = Mode())
			{
				M->SetSelectMode(EAnvilSelectMode::Face);
				M->SetActiveTool(EAnvilActiveTool::LoopCut);
			}
		} });

		// Mouse-driven tools: the on-screen slider that shows which way to drag.
		auto StartInset = []()
		{
			UAnvilEditorMode* M = Mode();
			AAnvilMeshActor* Box = Brushes.IsValidIndex(2) ? Brushes[2].Get() : nullptr;
			FEditorViewportClient* VC = GCurrentLevelEditingViewportClient;
			if (!M || !Box || !VC || !VC->Viewport)
			{
				return;
			}
			M->CancelActiveTool();
			M->SetSelectMode(EAnvilSelectMode::Face);
			const UE::Geometry::FGroupTopology& Topo = Box->GetGroupTopology();
			if (Topo.Groups.Num() > 0)
			{
				M->SetFaceSelection({ Topo.Groups[0].GroupID });
			}
			M->SetActiveTool(EAnvilActiveTool::Inset);
			if (FAnvilTool* Tool = M->GetActiveTool())
			{
				const FIntPoint Size = VC->Viewport->GetSizeXY();
				Tool->OnMouseMove(VC, Size.X / 2 - 120, Size.Y / 2);
			}
		};
		Steps.Add({ TEXT("05b_inset_start"), StartInset });
		Steps.Add({ TEXT("05c_inset_drag"), []()
		{
			UAnvilEditorMode* M = Mode();
			FEditorViewportClient* VC = GCurrentLevelEditingViewportClient;
			if (FAnvilTool* Tool = M && VC && VC->Viewport ? M->GetActiveTool() : nullptr)
			{
				const FIntPoint Size = VC->Viewport->GetSizeXY();
				Tool->OnMouseMove(VC, Size.X / 2 + 40, Size.Y / 2 - 60);
			}
		} });

		Steps.Add({ TEXT("06_shaded_unlit"), [&State]()
		{
			UAnvilEditorMode* M = Mode();
			AAnvilMeshActor* Box = Brushes.IsValidIndex(2) ? Brushes[2].Get() : nullptr;
			if (M && Box)
			{
				// Selected faces must stay tinted in Shaded Unlit.
				M->CancelActiveTool();
				M->SetSelectMode(EAnvilSelectMode::Face);
				const UE::Geometry::FGroupTopology& Topo = Box->GetGroupTopology();
				TArray<int32> Faces;
				for (int32 i = 0; i < FMath::Min(3, Topo.Groups.Num()); ++i)
				{
					Faces.Add(Topo.Groups[i * 2 % Topo.Groups.Num()].GroupID);
				}
				M->SetFaceSelection(Faces);
			}
			State.bShadedUnlit = true;
			FAnvilEditorModule::Get().SetShadedUnlitEnabled(true);
		} });

		Steps.Add({ TEXT("07_static_meshes_lit"), [&State]()
		{
			State.bShadedUnlit = false;
			FAnvilEditorModule::Get().SetShadedUnlitEnabled(false);
			if (GEditor)
			{
				GEditor->SelectNone(false, true, false);
			}
			AAnvilMeshActor::FlushAllStaticMeshes(nullptr);
			for (const TWeakObjectPtr<AAnvilMeshActor>& Brush : Brushes)
			{
				if (Brush.IsValid())
				{
					UE_LOG(LogAnvilUIShots, Display, TEXT("%s: static mesh %s, out of date %d"), *Brush->GetActorLabel(),
						Brush->GeneratedStaticMesh ? TEXT("built") : TEXT("MISSING"), Brush->IsStaticMeshOutOfDate() ? 1 : 0);
				}
			}
		} });

		// Play In Editor: the duplicated brushes must arrive as built static meshes with collision.
		Steps.Add({ TEXT(""), []()
		{
			if (GEditor)
			{
				GEditor->RequestPlaySession(FRequestPlaySessionParams());
			}
		} });
		Steps.Add({ TEXT(""), []() {} });
		Steps.Add({ TEXT("08_play_in_editor"), []()
		{
			UWorld* PlayWorld = GEditor ? GEditor->PlayWorld.Get() : nullptr;
			if (!PlayWorld)
			{
				UE_LOG(LogAnvilUIShots, Error, TEXT("PIE did not start"));
				return;
			}
			int32 NumBrushes = 0;
			int32 NumGood = 0;
			for (TActorIterator<AAnvilMeshActor> It(PlayWorld); It; ++It)
			{
				++NumBrushes;
				const UStaticMeshComponent* Comp = It->GetAnvilStaticMeshComponent();
				const UStaticMesh* Mesh = Comp ? Comp->GetStaticMesh() : nullptr;
				const bool bGood = Mesh && Mesh->GetRenderData() && Mesh->GetRenderData()->LODResources.Num() > 0
					&& Mesh->GetRenderData()->LODResources[0].GetNumTriangles() > 0
					&& Comp->GetVisibleFlag() && Comp->GetCollisionEnabled() != ECollisionEnabled::NoCollision
					&& Mesh->GetOuter() == *It;

				// And something can actually stand on it.
				FHitResult Hit;
				const FBox Bounds = It->GetComponentsBoundingBox(true);
				const bool bBlocks = PlayWorld->LineTraceSingleByChannel(Hit, Bounds.GetCenter() + FVector(0, 0, 5000), Bounds.GetCenter() - FVector(0, 0, 100), ECC_WorldStatic)
					&& Hit.GetActor() == *It;
				NumGood += (bGood && bBlocks) ? 1 : 0;
				UE_LOG(LogAnvilUIShots, Display, TEXT("PIE %s: static mesh ok %d, collision ok %d"), *It->GetName(), bGood ? 1 : 0, bBlocks ? 1 : 0);
			}
			UE_LOG(LogAnvilUIShots, Display, TEXT("PIE brushes: %d of %d are working static meshes"), NumGood, NumBrushes);
		} });
		Steps.Add({ TEXT(""), []()
		{
			if (GEditor)
			{
				GEditor->RequestEndPlayMap();
			}
		} });
	}

	void Run(const TArray<FString>& Args)
	{
		OutputDir = Args.Num() > 0 ? Args[0] : FPaths::ProjectSavedDir() / TEXT("AnvilShots");
		IFileManager::Get().MakeDirectory(*OutputDir, true);

		const FAnvilEditorState& State = FAnvilEditorState::Get();
		SavedActiveMaterial = State.ActiveMaterial;
		SavedRecentMaterials = State.RecentMaterials;
		SavedPanelTab = State.PanelTab;
		SavedCommandUsage = State.CommandUsage;
		bSavedShadedUnlit = State.bShadedUnlit;

		Steps.Reset();
		Brushes.Reset();
		StepIndex = 0;
		bActionDone = false;
		BuildSteps();
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&Tick), 0.0f);
	}

	FAutoConsoleCommand Command(
		TEXT("Anvil.UIShots"),
		TEXT("Save screenshots of the Anvil UI in its main states to the given folder, then quit"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&Run));
}
