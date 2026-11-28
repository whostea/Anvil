#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleInterface.h"
#include "Templates/SharedPointer.h"
#include "Containers/Ticker.h"
#include "UObject/WeakObjectPtr.h"

class FAnvilShadedUnlitViewExtension;
class SDockTab;
class FSpawnTabArgs;
class SAnvilFastTextureWindow;
class AActor;
class AAnvilMeshActor;
class UActorFactory;
class UMaterialInterface;
class UObject;
struct FAssetData;

class ANVILEDITOR_API FAnvilEditorModule : public IModuleInterface
{
public:
	static const FName FastTextureTabName;

	static FAnvilEditorModule& Get();

	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

	void SetShadedUnlitEnabled(bool bEnabled);
	bool IsShadedUnlitEnabled() const;

	void OpenFastTextureWindow();
	void NotifyFastTextureSelectionChanged();
	TSharedPtr<SAnvilFastTextureWindow> GetFastTextureWidget() const { return FastTextureWidget.Pin(); }

private:
	void RegisterMenus();
	TSharedRef<SDockTab> SpawnFastTextureTab(const FSpawnTabArgs& Args);

	/** Background static mesh rebuilds of brushes that are no longer being edited. */
	bool TickStaticMeshBuilds(float DeltaTime);

	// Dropping a material from the Content Browser onto a brush paints faces instead of replacing a whole material slot.
	void OnAssetDragStarted(const TArray<FAssetData>& Assets, UActorFactory* Factory);
	void OnApplyObjectToActor(UObject* Object, AActor* Actor);

	FTSTicker::FDelegateHandle StaticMeshTickHandle;
	FDelegateHandle PreBeginPIEHandle;
	FDelegateHandle AssetDragStartedHandle;
	FDelegateHandle ApplyObjectToActorHandle;
	/** Material slots of every brush as they were when the drag started (the engine overwrites a slot on drop). */
	TMap<TWeakObjectPtr<AAnvilMeshActor>, TArray<TWeakObjectPtr<UMaterialInterface>>> MaterialsBeforeDrag;

	TSharedPtr<FAnvilShadedUnlitViewExtension, ESPMode::ThreadSafe> ShadedUnlitExtension;
	TWeakPtr<SAnvilFastTextureWindow> FastTextureWidget;
};
