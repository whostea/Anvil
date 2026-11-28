#include "Tests/AnvilInspectCommandlet.h"
#include "AnvilMeshActor.h"
#include "AnvilMeshOps.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Level.h"
#include "Engine/StaticMesh.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Engine/World.h"
#include "MeshDescription.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Serialization/MemoryReader.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"

using namespace UE::Geometry;

DEFINE_LOG_CATEGORY_STATIC(LogAnvilInspect, Log, All);

namespace AnvilInspectLocal
{
	/** What can make a result look broken, in one line per problem kind. Returns the number of problems. */
	int32 Diagnose(const FDynamicMesh3& Mesh, const FString& Label)
	{
		int32 Problems = 0;
		int32 Open = 0;
		for (int32 Eid : Mesh.EdgeIndicesItr())
		{
			Open += Mesh.IsBoundaryEdge(Eid) ? 1 : 0;
		}

		const FDynamicMeshUVOverlay* UVs = Mesh.HasAttributes() ? Mesh.Attributes()->PrimaryUV() : nullptr;
		const FDynamicMeshMaterialAttribute* Mat = Mesh.HasAttributes() ? Mesh.Attributes()->GetMaterialID() : nullptr;
		int32 Collapsed = 0;
		int32 NoUV = 0;
		int32 LoneMaterial = 0;
		TMap<int32, int32> MaterialCounts;
		FString Lone;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			if (UVs && UVs->IsSetTriangle(Tid))
			{
				FVector2f A, B, C;
				UVs->GetTriElements(Tid, A, B, C);
				if (FMath::Abs(double((B - A) ^ (C - A))) * 0.5 < Mesh.GetTriArea(Tid) * 1e-8 && Mesh.GetTriArea(Tid) > 1.0)
				{
					++Collapsed;
				}
			}
			else
			{
				++NoUV;
			}
			if (Mat)
			{
				const int32 M = Mat->GetValue(Tid);
				MaterialCounts.FindOrAdd(M)++;
				const FIndex3i Nbrs = Mesh.GetTriNeighbourTris(Tid);
				bool bShares = false;
				for (int32 j = 0; j < 3; ++j)
				{
					bShares |= Nbrs[j] != IndexConstants::InvalidID && Mat->GetValue(Nbrs[j]) == M;
				}
				if (!bShares)
				{
					++LoneMaterial;
					Lone += FString::Printf(TEXT(" [tri %d face %d material %d at %s]"), Tid, Mesh.GetTriangleGroup(Tid), M, *Mesh.GetTriCentroid(Tid).ToString());
				}
			}
		}
		FString Hist;
		for (const TPair<int32, int32>& P : MaterialCounts)
		{
			Hist += FString::Printf(TEXT(" slot%d:%d"), P.Key, P.Value);
		}
		Problems += (Open > 0) + (Collapsed > 0) + (NoUV > 0) + (LoneMaterial > 0);
		UE_LOG(LogAnvilInspect, Display, TEXT("    %s: %d tris, open edges %d, collapsed-UV tris %d, tris without UVs %d, materials%s, tris whose material no neighbour shares %d%s"),
			*Label, Mesh.TriangleCount(), Open, Collapsed, NoUV, *Hist, LoneMaterial, *Lone.Left(1500));
		return Problems;
	}

	/** OBJ with one object per polygroup, for a closer look. */
	void DumpObj(const FDynamicMesh3& Mesh, const FString& Path)
	{
		TMap<int32, TArray<int32>> Groups;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			Groups.FindOrAdd(Mesh.GetTriangleGroup(Tid)).Add(Tid);
		}
		FString Obj;
		for (int32 Vid = 0; Vid < Mesh.MaxVertexID(); ++Vid)
		{
			const FVector3d P = Mesh.IsVertex(Vid) ? Mesh.GetVertex(Vid) : FVector3d::Zero();
			Obj += FString::Printf(TEXT("v %.4f %.4f %.4f\n"), P.X, P.Y, P.Z);
		}
		for (const TPair<int32, TArray<int32>>& G : Groups)
		{
			Obj += FString::Printf(TEXT("g face%d\n"), G.Key);
			for (int32 Tid : G.Value)
			{
				const FIndex3i T = Mesh.GetTriangle(Tid);
				Obj += FString::Printf(TEXT("f %d %d %d\n"), T.A + 1, T.B + 1, T.C + 1);
			}
		}
		FFileHelper::SaveStringToFile(Obj, *Path);
	}

	/** Replays every bevel / inset saved by the tool (Saved/AnvilRepro) and reports on the saved and the replayed result. */
	int32 ReplayRepros()
	{
		const FString Dir = FPaths::ProjectSavedDir() / TEXT("AnvilRepro");
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(Dir / TEXT("*.bin")), true, false);
		Files.Sort();
		int32 Problems = 0;
		for (const FString& File : Files)
		{
			TArray<uint8> Bytes;
			if (!FFileHelper::LoadFileToArray(Bytes, *(Dir / File)))
			{
				continue;
			}
			FMemoryReader Ar(Bytes);
			int32 Version = 0, Kind = 0, Segments = 0;
			TArray<int32> Ids;
			double Amount = 0.0, Roundness = 0.0, Tile = 100.0;
			TArray<FString> Slots;
			Ar << Version << Kind << Ids << Amount << Segments << Roundness << Tile << Slots;
			FDynamicMesh3 Before, After;
			Before.Serialize(Ar);
			After.Serialize(Ar);

			FString SlotList;
			for (int32 i = 0; i < Slots.Num(); ++i)
			{
				SlotList += FString::Printf(TEXT(" %d=%s"), i, *FPaths::GetBaseFilename(Slots[i]));
			}
			UE_LOG(LogAnvilInspect, Display, TEXT("Repro %s: %s on %d elements, amount %.2f, segments %d, roundness %.2f, slots:%s"),
				*File, Kind == 0 ? TEXT("bevel edges") : (Kind == 1 ? TEXT("bevel faces") : TEXT("inset")), Ids.Num(), Amount, Segments, Roundness, *SlotList);
			Problems += Diagnose(Before, TEXT("before"));
			Problems += Diagnose(After, TEXT("saved result"));

			FDynamicMesh3 Replay(Before);
			const FAnvilGroupTopology Topo(&Replay);
			if (Kind == 0)
			{
				for (int32 Eid : Ids)
				{
					if (!Topo.Edges.IsValidIndex(Eid))
					{
						continue;
					}
					const FGroupTopology::FGroupEdge& E = Topo.Edges[Eid];
					const FGroupTopology::FGroup* GA = Topo.FindGroupByID(E.Groups.A);
					const FGroupTopology::FGroup* GB = Topo.FindGroupByID(E.Groups.B);
					const FVector3d NA = GA ? FAnvilMeshOps::ComputeGroupAverageNormal(Replay, GA->Triangles) : FVector3d::Zero();
					const FVector3d NB = GB ? FAnvilMeshOps::ComputeGroupAverageNormal(Replay, GB->Triangles) : FVector3d::Zero();
					UE_LOG(LogAnvilInspect, Display, TEXT("    edge %d: %s -> %s (%d verts), faces %d / %d, normals %s / %s"), Eid,
						*Replay.GetVertex(E.Span.Vertices[0]).ToString(), *Replay.GetVertex(E.Span.Vertices.Last()).ToString(), E.Span.Vertices.Num(),
						E.Groups.A, E.Groups.B, *NA.ToString(), *NB.ToString());
				}
			}
			DumpObj(Before, Dir / (FPaths::GetBaseFilename(File) + TEXT("_before.obj")));
			DumpObj(After, Dir / (FPaths::GetBaseFilename(File) + TEXT("_after.obj")));
			bool bOk = false;
			if (Kind == 0)
			{
				bOk = FAnvilMeshOps::BevelEdges(Replay, Topo, Ids, Amount, Segments, Roundness, Tile);
			}
			else if (Kind == 1)
			{
				bOk = FAnvilMeshOps::BevelFaces(Replay, Topo, Ids, Amount, Segments, Roundness, Tile);
			}
			else
			{
				TArray<int32> Inner;
				bOk = FAnvilMeshOps::InsetFaces(Replay, Ids, Amount, Tile, Inner);
			}
			UE_LOG(LogAnvilInspect, Display, TEXT("    replay %s"), bOk ? TEXT("ok") : TEXT("FAILED"));
			DumpObj(Replay, Dir / (FPaths::GetBaseFilename(File) + TEXT("_replay.obj")));
			Problems += Diagnose(Replay, TEXT("replayed result"));
		}
		return Problems;
	}
}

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

	int32 Problems = AnvilInspectLocal::ReplayRepros();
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
			// Triangles whose UVs collapsed (much smaller in UV than their size in the world says): they show as
			// one flat colour of the texture.
			int32 UVCollapsed = 0;
			FString UVDetails;
			if (const FDynamicMeshUVOverlay* UVs = Mesh->HasAttributes() ? Mesh->Attributes()->PrimaryUV() : nullptr)
			{
				for (int32 Tid : Mesh->TriangleIndicesItr())
				{
					if (!UVs->IsSetTriangle(Tid))
					{
						continue;
					}
					FVector2f A, B, C;
					UVs->GetTriElements(Tid, A, B, C);
					const double UVArea = FMath::Abs(double((B - A) ^ (C - A))) * 0.5;
					const double Area = Mesh->GetTriArea(Tid);
					// 1 tile per 100..1000 units: a healthy triangle has UV area >= Area / 1e6.
					if (Area > 1.0 && UVArea < Area * 1e-8)
					{
						++UVCollapsed;
						UVDetails += FString::Printf(TEXT(" [tri %d face %d area %.0f uv (%.3f,%.3f) (%.3f,%.3f) (%.3f,%.3f)]"), Tid, Mesh->GetTriangleGroup(Tid), Area, A.X, A.Y, B.X, B.Y, C.X, C.Y);
					}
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

			const bool bBad = UVCollapsed > 0 || OpenEdges > 0 || Tiny > 0 || AgainstFace > 0 || BentFaces > 0 || (StaticTris >= 0 && StaticTris != Mesh->TriangleCount());
			Problems += bBad ? 1 : 0;
			UE_LOG(LogAnvilInspect, Display, TEXT("  %s %s: %d tris (static mesh %d), %d faces, open edges %d, tiny tris %d, tris turned against their face %d, bent faces %d%s"),
				bBad ? TEXT("BAD ") : TEXT("ok  "), *Brush->GetActorLabel(), Mesh->TriangleCount(), StaticTris, Groups.Num(),
				OpenEdges, Tiny, AgainstFace, BentFaces, *Details.Left(2000));
			{
				// Material slots and per-face material + UV box, for a closer look at one brush.
				FString SlotList;
				if (UStaticMeshComponent* SMC = Brush->GetStaticMeshComponent())
				{
					for (int32 i = 0; i < SMC->GetNumMaterials(); ++i)
					{
						SlotList += FString::Printf(TEXT(" %d=%s"), i, SMC->GetMaterial(i) ? *SMC->GetMaterial(i)->GetName() : TEXT("None"));
					}
				}
				UE_LOG(LogAnvilInspect, Display, TEXT("      static mesh component slots:%s"), *SlotList);
				AnvilInspectLocal::Diagnose(*Mesh, TEXT("editable mesh"));
				const FDynamicMeshUVOverlay* FaceUVs = Mesh->Attributes()->PrimaryUV();
				const FDynamicMeshMaterialAttribute* FaceMats = Mesh->Attributes()->GetMaterialID();
				for (const TPair<int32, TArray<int32>>& G : Groups)
				{
					FBox2f Box(ForceInit);
					TSet<int32> Mats;
					for (int32 Tid : G.Value)
					{
						FVector2f A, B, C;
						FaceUVs->GetTriElements(Tid, A, B, C);
						Box += A; Box += B; Box += C;
						Mats.Add(FaceMats->GetValue(Tid));
					}
					FString MatStr;
					for (int32 M : Mats) { MatStr += FString::Printf(TEXT("%d "), M); }
					UE_LOG(LogAnvilInspect, Display, TEXT("      face %d: %d tris, normal %s, material %s, uv (%.3f,%.3f)-(%.3f,%.3f)"), G.Key, G.Value.Num(),
						*FAnvilMeshOps::ComputeGroupAverageNormal(*Mesh, G.Value).ToString(), *MatStr, Box.Min.X, Box.Min.Y, Box.Max.X, Box.Max.Y);
				}
			}
			if (UVCollapsed > 0)
			{
				UE_LOG(LogAnvilInspect, Display, TEXT("      %d triangles with collapsed UVs:%s"), UVCollapsed, *UVDetails.Left(3000));
			}
			if (OpenEdges > 0 && OpenEdges <= 40)
			{
				UE_LOG(LogAnvilInspect, Display, TEXT("%s"), *OpenList);
			}
			if (bBad)
			{
				// OBJ with one object per face, for a closer look.
				FString Obj;
				for (int32 Vid = 0; Vid < Mesh->MaxVertexID(); ++Vid)
				{
					const FVector3d P = Mesh->IsVertex(Vid) ? Mesh->GetVertex(Vid) : FVector3d::Zero();
					Obj += FString::Printf(TEXT("v %.4f %.4f %.4f\n"), P.X, P.Y, P.Z);
				}
				for (const TPair<int32, TArray<int32>>& G : Groups)
				{
					Obj += FString::Printf(TEXT("g face%d\n"), G.Key);
					for (int32 Tid : G.Value)
					{
						const FIndex3i T = Mesh->GetTriangle(Tid);
						Obj += FString::Printf(TEXT("f %d %d %d\n"), T.A + 1, T.B + 1, T.C + 1);
					}
				}
				const FString Path = FPaths::ProjectSavedDir() / TEXT("AnvilInspect") / FString::Printf(TEXT("%s_%s.obj"), *Brush->GetActorLabel(), *Brush->GetName());
				FFileHelper::SaveStringToFile(Obj, *Path);
			}
		}
	}
	return Problems;
}
