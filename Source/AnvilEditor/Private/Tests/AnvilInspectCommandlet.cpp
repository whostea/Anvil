#include "Tests/AnvilInspectCommandlet.h"
#include "AnvilMeshActor.h"
#include "AnvilMeshOps.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Level.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "MeshDescription.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"

using namespace UE::Geometry;

DEFINE_LOG_CATEGORY_STATIC(LogAnvilInspect, Log, All);

UAnvilInspectCommandlet::UAnvilInspectCommandlet()
{
	IsClient = false;
	IsServer = false;
	IsEditor = true;
	LogToConsole = true;
}

int32 UAnvilInspectCommandlet::Main(const FString& Params)
{
	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
	Registry.SearchAllAssets(true);
	TArray<FAssetData> Maps;
	Registry.GetAssetsByClass(UWorld::StaticClass()->GetClassPathName(), Maps);

	int32 Problems = 0;
	for (const FAssetData& MapData : Maps)
	{
		if (!MapData.PackageName.ToString().StartsWith(TEXT("/Game")))
		{
			continue;
		}
		UWorld* World = Cast<UWorld>(MapData.GetAsset());
		if (!World || !World->PersistentLevel)
		{
			continue;
		}
		UE_LOG(LogAnvilInspect, Display, TEXT("Map %s"), *MapData.PackageName.ToString());

		for (AActor* Actor : World->PersistentLevel->Actors)
		{
			AAnvilMeshActor* Brush = Cast<AAnvilMeshActor>(Actor);
			const FDynamicMesh3* Mesh = Brush ? Brush->GetAnvilMesh() : nullptr;
			if (!Mesh)
			{
				continue;
			}

			int32 OpenEdges = 0;
			FString OpenList;
			for (int32 Eid : Mesh->EdgeIndicesItr())
			{
				if (Mesh->IsBoundaryEdge(Eid))
				{
					++OpenEdges;
					const FIndex2i V = Mesh->GetEdgeV(Eid);
					const int32 Tri = Mesh->GetEdgeT(Eid).A;
					OpenList += FString::Printf(TEXT("\n      open edge %s -> %s (face %d, normal %s)"), *Mesh->GetVertex(V.A).ToString(), *Mesh->GetVertex(V.B).ToString(),
						Mesh->GetTriangleGroup(Tri), *Mesh->GetTriNormal(Tri).ToString());
				}
			}
			int32 Tiny = 0;
			int32 AgainstFace = 0;
			int32 BentFaces = 0;
			TMap<int32, TArray<int32>> Groups;
			for (int32 Tid : Mesh->TriangleIndicesItr())
			{
				Groups.FindOrAdd(Mesh->GetTriangleGroup(Tid)).Add(Tid);
				Tiny += Mesh->GetTriArea(Tid) < 0.01 ? 1 : 0;
			}
			FString Details;
			for (const TPair<int32, TArray<int32>>& G : Groups)
			{
				const FVector3d N = FAnvilMeshOps::ComputeGroupAverageNormal(*Mesh, G.Value);
				bool bBent = false;
				for (int32 Tid : G.Value)
				{
					if (Mesh->GetTriArea(Tid) < 0.01)
					{
						continue;
					}
					const double Dot = Mesh->GetTriNormal(Tid).Dot(N);
					if (Dot < -0.5)
					{
						++AgainstFace;
						Details += FString::Printf(TEXT(" [tri %d of face %d turned around, centre %s]"), Tid, G.Key, *Mesh->GetTriCentroid(Tid).ToString());
					}
					else if (Dot < 0.999)
					{
						bBent = true;
					}
				}
				BentFaces += bBent ? 1 : 0;
			}

			int32 StaticTris = -1;
			if (UStaticMesh* SM = Brush->GetStaticMeshComponent() ? Brush->GetStaticMeshComponent()->GetStaticMesh() : nullptr)
			{
				if (const FMeshDescription* Desc = SM->GetMeshDescription(0))
				{
					StaticTris = Desc->Triangles().Num();
				}
			}

			const bool bBad = OpenEdges > 0 || Tiny > 0 || AgainstFace > 0 || BentFaces > 0 || (StaticTris >= 0 && StaticTris != Mesh->TriangleCount());
			Problems += bBad ? 1 : 0;
			UE_LOG(LogAnvilInspect, Display, TEXT("  %s %s: %d tris (static mesh %d), %d faces, open edges %d, tiny tris %d, tris turned against their face %d, bent faces %d%s"),
				bBad ? TEXT("BAD ") : TEXT("ok  "), *Brush->GetActorLabel(), Mesh->TriangleCount(), StaticTris, Groups.Num(),
				OpenEdges, Tiny, AgainstFace, BentFaces, *Details.Left(2000));
			if (OpenEdges > 0 && OpenEdges <= 40)
			{
				UE_LOG(LogAnvilInspect, Display, TEXT("%s"), *OpenList);
			}
		}
	}
	return Problems;
}
