#pragma once

#include "CoreMinimal.h"
#include "SceneViewExtension.h"
#include "UObject/StrongObjectPtr.h"
#include <atomic>

class UMaterial;

/**
 * Scene View Extension implementing the "Shaded Unlit" viewport mode.
 * Injects a transient PostProcess material that renders BaseColor shaded by a crisp
 * camera-attached studio key + hemisphere fill using GBuffer WorldNormal (passing sky through untouched).
 * Requires zero level lights and zero engine shader modifications.
 */
class ANVILEDITOR_API FAnvilShadedUnlitViewExtension : public FSceneViewExtensionBase
{
public:
	FAnvilShadedUnlitViewExtension(const FAutoRegister& AutoRegister);
	virtual ~FAnvilShadedUnlitViewExtension() override;

	void SetEnabled(bool bInEnabled);
	bool IsEnabled() const { return bEnabled.load(); }

	// ISceneViewExtension interface
	virtual void SetupViewFamily(FSceneViewFamily& InViewFamily) override {}
	virtual void SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView) override;
	virtual void BeginRenderViewFamily(FSceneViewFamily& InViewFamily) override {}
	virtual int32 GetPriority() const override { return 100; }
	virtual bool IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const override;

	void Cleanup();

private:
	void EnsurePostProcessMaterial();

	// Written from the game thread; atomic so a read from any other thread (e.g. a render-thread callback) is well defined
	std::atomic<bool> bEnabled{ false };
	TStrongObjectPtr<UMaterial> ShadedUnlitMaterial;
};
