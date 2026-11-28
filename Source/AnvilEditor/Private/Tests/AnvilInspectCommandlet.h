#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "AnvilInspectCommandlet.generated.h"

/**
 * Health report of the Anvil brushes saved in the project's maps.
 *
 *   UnrealEditor-Cmd.exe <project> -run=AnvilInspect
 *
 * Loads every map under /Game and, for each brush, logs what can make it look broken: open (hole) edges,
 * zero-area triangles, triangles turned against their own face, bent faces, and whether the generated static
 * mesh has the same triangle count as the editable mesh. Read-only: nothing is saved.
 */
UCLASS()
class UAnvilInspectCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UAnvilInspectCommandlet();

	virtual int32 Main(const FString& Params) override;
};
