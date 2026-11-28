#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "AnvilSelfTestCommandlet.generated.h"

/**
 * Headless regression test for the Anvil geometry kernel (FAnvilMeshOps).
 *
 *   UnrealEditor-Cmd.exe <project> -run=AnvilSelfTest
 *
 * Builds every primitive, runs each mesh operation on a box and checks the result is still a valid,
 * correctly oriented mesh with the expected volume / face count and complete attributes.
 * Returns the number of failed checks (0 = everything passed).
 */
UCLASS()
class UAnvilSelfTestCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UAnvilSelfTestCommandlet();

	virtual int32 Main(const FString& Params) override;
};
