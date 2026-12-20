#include "NetSyncComponent.h"

#include "GameFramework/Actor.h"
#include "IPAddress.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
#include "TimerManager.h"
#include "..\..\Shared\Protocol.h"

#include "MyCharacter.h"
#include "EnemyCharacter.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"

#include "Projectile.h"

#include "Terrain/VoxelEditShared.h"
#include "VoxelWorld.h"
#include "VoxelTools/VoxelDataTools.h"
#include "Kismet/GameplayStatics.h"

#include "VoxelData/VoxelData.h"
#include "VoxelData/VoxelDataImpl.inl"
#include "VoxelTools/VoxelToolHelpers.h"

#include "Inventory/ItemTypes.h"
#include "Craft/PlacedObject.h"
#include "Components/CapsuleComponent.h"

#include "Engine/StaticMeshActor.h"
#include "Components/StaticMeshComponent.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"

#include "Math/RandomStream.h"

UNetSyncComponent::UNetSyncComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    Inventory.SetNumZeroed(ITEM_COUNT);
    Gauges.SetNumZeroed(ITEM_COUNT);
    InventorySlots.SetNum(INVENTORY_SLOTS);
}

void UNetSyncComponent::BeginPlay()
{
    Super::BeginPlay();

    // 원격 플레이어 표시용으로 스폰된 복제본은 컨트롤러가 없다 -> 접속하지 않는다
    APawn* OwnerPawn = Cast<APawn>(GetOwner());
    if (!OwnerPawn || !OwnerPawn->IsLocallyControlled())
    {
        return;
    }

    ConnectToServer();

    if (AActor* Owner = GetOwner())
    {
        Owner->GetWorldTimerManager().SetTimer(SendTimerHandle, this, &UNetSyncComponent::SendPositionTick, 1.0f / 30.0f, true);
    }

    ValidateItemTable();
}

void UNetSyncComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    if (AActor* Owner = GetOwner())
    {
        Owner->GetWorldTimerManager().ClearTimer(SendTimerHandle);
        Owner->GetWorldTimerManager().ClearTimer(RecvTimerHandle);
    }

    if (Socket)
    {
        Socket->Close();
        ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
        Socket = nullptr;
    }

    Super::EndPlay(EndPlayReason);
}


void UNetSyncComponent::ConnectToServer()
{
    ISocketSubsystem* SocketSubsystem = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
    if (!SocketSubsystem)
    {
        return;
    }

    Socket = SocketSubsystem->CreateSocket(NAME_Stream, TEXT("NetSyncSocket"), false);
    if (!Socket)
    {
        return;
    }
    //===========================================
    // TCP_NODELAY 옵션 켜기 (Nagle 알고리즘 끄기)
    Socket->SetNoDelay(true);
    //===========================================

    TSharedRef<FInternetAddr> Addr = SocketSubsystem->CreateInternetAddr();
    bool bIsValidIp = false;
    Addr->SetIp(*ServerIP, bIsValidIp);
    Addr->SetPort(ServerPort);

    if (!bIsValidIp || !Socket->Connect(*Addr))
    {
        UE_LOG(LogTemp, Warning, TEXT("NetSyncComponent: failed to connect to %s:%d"), *ServerIP, ServerPort);
        SocketSubsystem->DestroySocket(Socket);
        Socket = nullptr;
    }
}

void UNetSyncComponent::SendToServer(float X, float Y, float Z, float Pitch, float Yaw, float Roll)
{
    if (!Socket)
    {
        return;
    }

    cs_packet_player_move mp;
    mp.m_size = sizeof(mp);
    mp.m_type = PKT_C2S_PLAYER_MOVE;
    mp.m_x = X;
    mp.m_y = Y;
    mp.m_z = Z;
    mp.m_pitch = Pitch;
    mp.m_yaw = Yaw;
    mp.m_roll = Roll;

    int32 BytesSent = 0;
    if (!Socket->Send(reinterpret_cast<const uint8*>(&mp), sizeof(mp), BytesSent))
    {
        UE_LOG(LogTemp, Warning, TEXT("NetSyncComponent: send failed"));
    }
}

void UNetSyncComponent::SendAttack(const FVector& Origin, const FVector& Direction)
{
    if (!Socket)
    {
        return;
    }

    const FVector Dir = Direction.GetSafeNormal();

    cs_packet_player_attack ap;
    ap.m_size = sizeof(ap);
    ap.m_type = PKT_C2S_PLAYER_ATTACK;
    ap.m_target_monster_id = -1;   // 서버가 안 쓰지만 구조체에 남아있으니 채워둠
    ap.m_origin_x = Origin.X;
    ap.m_origin_y = Origin.Y;
    ap.m_origin_z = Origin.Z;
    ap.m_dir_x = Dir.X;
    ap.m_dir_y = Dir.Y;
    ap.m_dir_z = Dir.Z;

    int32 BytesSent = 0;
    if (!Socket->Send(reinterpret_cast<const uint8*>(&ap), sizeof(ap), BytesSent))
    {
        UE_LOG(LogTemp, Warning, TEXT("NetSyncComponent: attack send failed"));
    }
}

void UNetSyncComponent::SendFireEvent(const FVector& MuzzleLocation, const FVector& Direction)
{
    if (!Socket)
    {
        return;
    }

    const FVector NormalizedDir = Direction.GetSafeNormal();

    cs_packet_player_fire fp;
    fp.m_size = sizeof(fp);
    fp.m_type = PKT_C2S_FIRE;
    fp.m_muzzle_x = MuzzleLocation.X;
    fp.m_muzzle_y = MuzzleLocation.Y;
    fp.m_muzzle_z = MuzzleLocation.Z;
    fp.m_dir_x = NormalizedDir.X;
    fp.m_dir_y = NormalizedDir.Y;
    fp.m_dir_z = NormalizedDir.Z;

    int32 BytesSent = 0;
    if (!Socket->Send(reinterpret_cast<const uint8*>(&fp), sizeof(fp), BytesSent))
    {
        UE_LOG(LogTemp, Warning, TEXT("NetSyncComponent: fire event send failed"));
    }
}

void UNetSyncComponent::RequestTerrainEdit(uint8 Op, const FVector& CenterCm, float RadiusCm)
{
    //===========================================
	// 서버에 편집 요청을 보낼 때, 너무 자주 보내지 않도록 제한
    const double Now = FPlatformTime::Seconds();

    // ① 간격 제한: 0.1초 안에 또 오면 무시
    if (Now - LastEditSendTime < EditInterval) return;

    //// ② 같은 자리 반복 무시: 직전과 같은 작업을 거의 같은 자리에 하면 보낼 필요 없음
    //if (Op == LastEditOp &&
    //    FVector::DistSquared(CenterCm, LastEditCenter) < FMath::Square(RadiusCm * 0.3f))
    //{
    //    return;
    //}

    LastEditSendTime = Now;
    LastEditCenter = CenterCm;
    LastEditOp = Op;
	//===========================================

    cs_packet_terrain_edit Pkt;
    Pkt.m_size = sizeof(Pkt);
    Pkt.m_type = PKT_C2S_TERRAIN_EDIT;
    Pkt.m_op = Op;
    Pkt.m_x = static_cast<float>(CenterCm.X);
    Pkt.m_y = static_cast<float>(CenterCm.Y);
    Pkt.m_z = static_cast<float>(CenterCm.Z);
    Pkt.m_radius = RadiusCm;

    int32 BytesSent = 0;
    if (!Socket || !Socket->Send(reinterpret_cast<const uint8*>(&Pkt), sizeof(Pkt), BytesSent))
    {
        UE_LOG(LogTemp, Warning, TEXT("NetSyncComponent: terrain edit send failed"));
    }
}

void UNetSyncComponent::HandleTerrainEdit(const sc_packet_terrain_edit* Pkt)
{
    AVoxelWorld* World = GetVoxelWorld();
    if (!World) return;

    // 서버 FVoxelField::ApplyEdit 과 "똑같이" 변환하고 자른다
    // 여기가 서버와 한 글자라도 다르면 결과가 어긋난다
    const double Cx = VoxelEdit::ToVoxel(Pkt->m_x);
    const double Cy = VoxelEdit::ToVoxel(Pkt->m_y);
    const double Cz = VoxelEdit::ToVoxel(Pkt->m_z);
    double R = VoxelEdit::ToVoxel(Pkt->m_radius);
    if (R > VoxelEdit::MAX_RADIUS_VOX) R = VoxelEdit::MAX_RADIUS_VOX;

    const int32 N = FMath::Min<int32>(Pkt->m_num_touched, TerrainPkt::MAX_TOUCHED);
    for (int32 i = 0; i < N; ++i)
    {
        const terrain_touched& T = Pkt->m_touched[i];
        const FIntVector Key(T.m_kx, T.m_ky, T.m_kz);
        uint32& Local = TerrainVersions.FindOrAdd(Key);   // 처음 보는 청크면 0

        if (Local >= T.m_version)
        {
            continue;                                     // 이미 반영됨
        }

        if (Local + 1 == T.m_version)
        {
            // 바로 다음 버전: 적용하고 버전 올림
            ApplyEditToChunk(World, Key, Pkt->m_op, Cx, Cy, Cz, R);
            Local = T.m_version;
        }
        else
        {
            // 중간 편집을 놓침: 지금 적용하면 틀린 결과가 나오므로 표시만
            StaleChunks.Add(Key);
            UE_LOG(LogTemp, Warning, TEXT("[terrain] 청크 (%d,%d,%d) 버전 건너뜀: 내 %u, 서버 %u"),
                Key.X, Key.Y, Key.Z, Local, T.m_version);
        }
    }
}

void UNetSyncComponent::ApplyEditToChunk(AVoxelWorld* World, const FIntVector& K,
    uint8 Op, double Cx, double Cy, double Cz, double R)
{
    int32_t MinX, MinY, MinZ, MaxX, MaxY, MaxZ;
    VoxelEdit::SphereBounds(Cx, Cy, Cz, R, MinX, MinY, MinZ, MaxX, MaxY, MaxZ);

    // 그중 이 청크에 걸친 부분만
    const int32 C = VoxelEdit::CHUNK;
    const int32 X0 = FMath::Max<int32>(MinX, K.X * C), X1 = FMath::Min<int32>(MaxX, K.X * C + C - 1);
    const int32 Y0 = FMath::Max<int32>(MinY, K.Y * C), Y1 = FMath::Min<int32>(MaxY, K.Y * C + C - 1);
    const int32 Z0 = FMath::Max<int32>(MinZ, K.Z * C), Z1 = FMath::Min<int32>(MaxZ, K.Z * C + C - 1);
    if (X0 > X1 || Y0 > Y1 || Z0 > Z1) return;

    const FVoxelIntBox Bounds(FIntVector(X0, Y0, Z0), FIntVector(X1 + 1, Y1 + 1, Z1 + 1));
    const VoxelEdit::EOp EOp = static_cast<VoxelEdit::EOp>(Op);

    FVoxelData& Data = World->GetData();
    {
        TVoxelScopeLock<EVoxelLockType::Write> Lock(Data, Bounds, FName(TEXT("NetTerrainEdit")));

        TVoxelDataImpl<> Impl(Data, false, false);
        Impl.Set<FVoxelValue>(Bounds, [&](int32 X, int32 Y, int32 Z, FVoxelValue& Value)
            {
                // 저장된 int16 을 그대로 사용 (float 변환 없음 → 서버와 비트 단위로 같음)
                const int16_t OldQ = Value.GetStorage();
                const int16_t NewQ = VoxelEdit::ApplySphere(OldQ, X, Y, Z, Cx, Cy, Cz, R, EOp);
                if (NewQ != OldQ)
                {
                    Value = FVoxelValue::InternalConstructor(NewQ);
                }
            });
    }

    FVoxelToolHelpers::UpdateWorld(World, Bounds);
}

AVoxelWorld* UNetSyncComponent::GetVoxelWorld()
{
    if (!CachedVoxelWorld.IsValid())
    {
        CachedVoxelWorld = Cast<AVoxelWorld>(
            UGameplayStatics::GetActorOfClass(GetWorld(), AVoxelWorld::StaticClass()));
    }
    return CachedVoxelWorld.Get();
}

AActor* UNetSyncComponent::FindPlayerActor(int32 Id) const
{
    if (Id == MyId) return GetOwner();
    if (AActor* const* Found = RemotePlayers.Find(Id)) return *Found;
    return nullptr;
}

USceneComponent* UNetSyncComponent::FindSuctionPoint(AActor* Actor, FName& OutSocket) const
{
    OutSocket = NAME_None;
    if (!Actor) return nullptr;

    // ① Suction 태그가 달린 컴포넌트
    if (USceneComponent* C = Actor->FindComponentByTag<USceneComponent>(SuctionTag)) return C;

    // ② 캐릭터 + 캐릭터에 붙은 액터(무기)에서 발사 소켓을 가진 컴포넌트
    TArray<AActor*> Actors;
    Actors.Add(Actor);
    Actor->GetAttachedActors(Actors, false, true);

    for (AActor* Each : Actors)
    {
        TArray<USceneComponent*> Comps;
        Each->GetComponents(Comps);
        for (USceneComponent* C : Comps)
        {
            if (C->DoesSocketExist(MuzzleSocketName))
            {
                OutSocket = MuzzleSocketName;
                return C;
            }
        }
    }

    // ③ 못 찾으면 캐릭터 중심
    return Actor->GetRootComponent();
}

void UNetSyncComponent::HandleDepositAdd(const sc_packet_deposit_add& Pkt)
{
    if (Deposits.Contains(Pkt.m_id)) return;

    FItemRow Row;

    if (!FindItemRow(Pkt.m_item, Row))
    {
        UE_LOG(
            LogTemp,
            Error,
            TEXT("[Deposit] ItemId %d의 데이터가 없습니다."),
            static_cast<int32>(Pkt.m_item)
        );
        return;
    }

    UStaticMesh* SelectedMesh = Row.DepositMesh.Get();
    
    TArray<UStaticMesh*> MeshCandidates;

    for (const TObjectPtr<UStaticMesh>& Mesh : Row.DepositMeshVariants)
    {
        if (Mesh.Get() != nullptr)
        {
            MeshCandidates.Add(Mesh.Get());
        }
    }

    if (MeshCandidates.Num() > 0)
    {
        FRandomStream RandomStream(Pkt.m_id);

        const int32 SelectedIndex =
            RandomStream.RandRange(0, MeshCandidates.Num() - 1);

        SelectedMesh = MeshCandidates[SelectedIndex];
    }

    // 배열과 기본 메시가 모두 비어 있다면 표시하지 않습니다.
    if (!SelectedMesh)
    {
        UE_LOG(
            LogTemp,
            Error,
            TEXT("[Deposit] ItemId %d에 사용할 메시가 없습니다."),
            static_cast<int32>(Pkt.m_item)
        );
        return;
    }

    // 송이 하나 = 액터 하나 + 인스턴스 메시 (조각 = 인스턴스)
    AActor* Holder = GetWorld()->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity);
    UInstancedStaticMeshComponent* ISM = NewObject<UInstancedStaticMeshComponent>(Holder);
    Holder->SetRootComponent(ISM);
    ISM->SetMobility(EComponentMobility::Movable);
    ISM->SetStaticMesh(SelectedMesh);
    ISM->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    ISM->RegisterComponent();

    FDepositView View;
    View.ISM = ISM;

    const int32 Count = FMath::Min<int32>(Pkt.m_count, MAX_DEPOSIT_PIECES);
    for (int32 i = 0; i < Count; ++i)
    {
        const deposit_piece_net& P = Pkt.m_pieces[i];
        const FVector Z(P.m_zx, P.m_zy, P.m_zz);
        const FVector X(P.m_xx, P.m_xy, P.m_xz);
        const FQuat   Rot = FRotationMatrix::MakeFromZX(Z, X).ToQuat();   // 서버와 같은 축 구성 (Y = Z × X)
        const FVector Scale = FVector(P.m_sx, P.m_sy, P.m_sz) * DEPOSIT_PIECE_BASE_SCALE;
        const FTransform T(Rot, FVector(P.m_x, P.m_y, P.m_z), Scale);

        View.Pieces.Add(T);

        const bool bAlive = ((Pkt.m_alive_mask >> i) & 1) != 0;
        if (bAlive) ++View.Alive;
        // 인스턴스 번호 = 조각 번호로 유지하기 위해, 없는 조각도 크기 0으로 넣어 둔다
        ISM->AddInstance(bAlive ? T : FTransform(Rot, T.GetLocation(), FVector::ZeroVector), true);
    }

    Deposits.Add(Pkt.m_id, MoveTemp(View));
}

void UNetSyncComponent::HandlePieceAbsorb(const sc_packet_piece_absorb& Pkt)
{
    FDepositView* View = Deposits.Find(Pkt.m_deposit_id);
    if (!View || !View->Pieces.IsValidIndex(Pkt.m_piece)) return;

    const FTransform PieceT = View->Pieces[Pkt.m_piece];
    UInstancedStaticMeshComponent* ISM = View->ISM.Get();
    UMaterialInterface* Mat = ISM ? ISM->GetMaterial(0) : nullptr;

    // 조각 숨기기 (크기 0)
    if (ISM)
        ISM->UpdateInstanceTransform(Pkt.m_piece,
            FTransform(PieceT.GetRotation(), PieceT.GetLocation(), FVector::ZeroVector), true, true);

    // 파편 연출: 바깥으로 튀어나왔다가 흡입구로 빨려 듦
    FName SuctionSocket;
    USceneComponent* Target = FindSuctionPoint(FindPlayerActor(Pkt.m_player_id), SuctionSocket);
    if (FragmentMesh && Target)
    {
        const FVector S = PieceT.GetScale3D() / DEPOSIT_PIECE_BASE_SCALE;
        const int32 Num = FMath::Clamp(FMath::RoundToInt(6.f * FMath::Pow(S.X * S.Y * S.Z, 0.6f)), 4, 12);
        const FVector PieceCenter = PieceT.TransformPosition(FVector(0.f, 0.f, 44.5f));   // 피벗이 바닥 중앙 기준

        FActorSpawnParameters Params;
        Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

        for (int32 k = 0; k < Num; ++k)
        {
            const FVector Local(FMath::FRandRange(-45.f, 45.f), FMath::FRandRange(-45.f, 45.f), FMath::FRandRange(5.f, 80.f));
            const FVector Start = PieceT.TransformPosition(Local);

            AStaticMeshActor* A = GetWorld()->SpawnActor<AStaticMeshActor>(Start, FRotator(FMath::FRand() * 360.f, FMath::FRand() * 360.f, 0.f), Params);
            if (!A) continue;

            UStaticMeshComponent* M = A->GetStaticMeshComponent();
            M->SetMobility(EComponentMobility::Movable);
            M->SetStaticMesh(FragmentMesh);
            M->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            if (Mat) M->SetMaterial(0, Mat);
            A->SetActorScale3D(FVector(FragmentScale));

            FVector Out = (Start - PieceCenter).GetSafeNormal();
            if (Out.IsNearlyZero()) Out = PieceT.GetRotation().GetUpVector();

            FFragment F;
            F.Actor = A;
            F.Target = Target;
            F.Socket = SuctionSocket;
            F.Start = Start;
            F.Burst = Start + Out * FragmentBurstDistance * FMath::FRandRange(0.5f, 1.f);
            F.Spin = FRotator(FMath::FRandRange(-720.f, 720.f), FMath::FRandRange(-720.f, 720.f), 0.f);
            F.Delay = k * 0.03f;
            Fragments.Add(F);
        }
    }

    // 송이를 다 빨아들였으면 정리
    if (--View->Alive <= 0)
    {
        if (ISM && ISM->GetOwner()) ISM->GetOwner()->Destroy();
        Deposits.Remove(Pkt.m_deposit_id);
    }
}

void UNetSyncComponent::UpdateFragments(float DeltaTime)
{
    for (int32 i = Fragments.Num() - 1; i >= 0; --i)
    {
        FFragment& F = Fragments[i];
        AActor* A = F.Actor.Get();
        USceneComponent* T = F.Target.Get();
        if (!A || !T)
        {
            if (A) A->Destroy();
            Fragments.RemoveAtSwap(i);
            continue;
        }

        F.Elapsed += DeltaTime;
        const float Local = F.Elapsed - F.Delay;
        if (Local < 0.f) continue;                               // 출발 대기

        FVector Pos;
        float   ScaleMul = 1.f;
        bool    bDone = false;

        if (Local < FragmentBurstTime)
        {
            // ① 튀어나옴 (감속)
            const float a = Local / FragmentBurstTime;
            const float e = 1.f - (1.f - a) * (1.f - a);
            Pos = FMath::Lerp(F.Start, F.Burst, e);
        }
        else
        {
            // ② 곡선을 따라 흡입구로 가속
            const float u = FMath::Clamp((Local - FragmentBurstTime) / FragmentFlyTime, 0.f, 1.f);
            const float e = u * u;
            const FVector Goal = T->GetSocketLocation(F.Socket);  // 소켓이 없으면 컴포넌트 위치
            const FVector Ctrl = F.Burst + (F.Burst - F.Start).GetSafeNormal() * FragmentBurstDistance;

            Pos = FMath::Square(1.f - e) * F.Burst + 2.f * (1.f - e) * e * Ctrl + FMath::Square(e) * Goal;
            ScaleMul = 1.f - 0.8f * e;
            bDone = (u >= 1.f);
        }

        A->SetActorLocation(Pos);
        A->AddActorWorldRotation(F.Spin * DeltaTime);
        A->SetActorScale3D(FVector(FragmentScale * ScaleMul));

        if (bDone)
        {
            A->Destroy();
            Fragments.RemoveAtSwap(i);
        }
    }
}

void UNetSyncComponent::HandleGauge(const sc_packet_gauge& Pkt)
{
    if (!Gauges.IsValidIndex(Pkt.m_item)) return;
    Gauges[Pkt.m_item] = Pkt.m_value;
    OnGaugeChanged.Broadcast(Pkt.m_item, (float)Pkt.m_value / GAUGE_MAX);
}

float UNetSyncComponent::GetGaugeRatio(int32 ItemId) const
{
    return Gauges.IsValidIndex(ItemId) ? (float)Gauges[ItemId] / GAUGE_MAX : 0.f;
}

void UNetSyncComponent::SendPositionTick()
{
    if (AActor* Owner = GetOwner())
    {
        const FVector Loc = Owner->GetActorLocation();
        const FRotator Rot = Owner->GetActorRotation();
        SendToServer(Loc.X, Loc.Y, Loc.Z, Rot.Pitch, Rot.Yaw, Rot.Roll);
    }
}

void UNetSyncComponent::ReceiveFromServer()
{
    if (!Socket)
    {
        return;
    }

    // 1. 소켓에 쌓인 데이터를 전부 RecvBuffer로 옮겨오기
    uint32 PendingDataSize = 0;
    while (Socket->HasPendingData(PendingDataSize))
    {
        uint8 Temp[4096];
        int32 BytesRead = 0;

        if (!Socket->Recv(Temp, sizeof(Temp), BytesRead))
        {
            break;
        }

        RecvBuffer.Append(Temp, BytesRead);
    }

    // 2. RecvBuffer에 쌓인 걸 패킷 단위로 잘라서 처리
    while (RecvBuffer.Num() >= sizeof(PACKET_HEADER))
    {
        PACKET_HEADER* Header = reinterpret_cast<PACKET_HEADER*>(RecvBuffer.GetData());

        if (RecvBuffer.Num() < Header->m_size)
        {
            break;
        }

        switch (Header->m_type)
        {
        case PKT_S2C_ADD_PLAYER:
        {
            const sc_packet_add_player* Pkt =
                reinterpret_cast<const sc_packet_add_player*>(RecvBuffer.GetData());
            AddPlayer(Pkt->m_id, Pkt->m_visual, FVector(Pkt->m_x, Pkt->m_y, Pkt->m_z), FRotator(Pkt->m_pitch, Pkt->m_yaw, Pkt->m_roll));
            break;
        }
        case PKT_S2C_PLAYER_POSITION:
        {
            const sc_packet_player_position* Pkt =
                reinterpret_cast<const sc_packet_player_position*>(RecvBuffer.GetData());
            UpdatePosition(Pkt->m_id, FVector(Pkt->m_x, Pkt->m_y, Pkt->m_z), FRotator(Pkt->m_pitch, Pkt->m_yaw, Pkt->m_roll));
            break;
        }
        case PKT_S2C_REMOVE_PLAYER:
        {
            const sc_packet_remove_player* Pkt =
                reinterpret_cast<const sc_packet_remove_player*>(RecvBuffer.GetData());
            RemovePlayer(Pkt->m_id);
            break;
        }
        case PKT_S2C_MONSTER_SPAWN:
        {
            const sc_packet_monster_spawn* Pkt =
                reinterpret_cast<const sc_packet_monster_spawn*>(RecvBuffer.GetData());
            AddMonster(Pkt->m_id, Pkt->m_monster_type, FVector(Pkt->m_x, Pkt->m_y, Pkt->m_z), Pkt->m_hp);
            break;
        }
        case PKT_S2C_MONSTER_POSITION:
        {
            const sc_packet_monster_position* Pkt =
                reinterpret_cast<const sc_packet_monster_position*>(RecvBuffer.GetData());
            UpdateMonsterPosition(Pkt->m_id, FVector(Pkt->m_x, Pkt->m_y, Pkt->m_z));
            break;
        }
        case PKT_S2C_ITEM_CHANGE:
        {
            const sc_packet_item_change* Pkt =
                reinterpret_cast<const sc_packet_item_change*>(RecvBuffer.GetData());
            HandleItemChange(*Pkt);
            break;
        }
        case PKT_S2C_MONSTER_ATTACK:
        {
            const sc_packet_monster_attack* Pkt =
                reinterpret_cast<const sc_packet_monster_attack*>(RecvBuffer.GetData());
            HandleMonsterAttack(Pkt->m_id, Pkt->m_target_id);
            break;
        }
        case PKT_S2C_MONSTER_HP:
        {
            const sc_packet_monster_hp* Pkt =
                reinterpret_cast<const sc_packet_monster_hp*>(RecvBuffer.GetData());
            UpdateMonsterHp(Pkt->m_id, Pkt->m_hp);
            break;
        }
        case PKT_S2C_MONSTER_REMOVE:
        {
            const sc_packet_monster_remove* Pkt =
                reinterpret_cast<const sc_packet_monster_remove*>(RecvBuffer.GetData());
            RemoveMonster(Pkt->m_id);
            break;
        }
        case PKT_S2C_PLAYER_FIRE:
        {
            const sc_packet_player_fire* Pkt =
                reinterpret_cast<const sc_packet_player_fire*>(RecvBuffer.GetData());
            SpawnRemoteFireCosmetic(
                FVector(Pkt->m_muzzle_x, Pkt->m_muzzle_y, Pkt->m_muzzle_z),
                FVector(Pkt->m_dir_x, Pkt->m_dir_y, Pkt->m_dir_z));
            break;
        }
        case PKT_S2C_PLAYER_HP:
        {
            const sc_packet_player_hp* Pkt =
                reinterpret_cast<const sc_packet_player_hp*>(RecvBuffer.GetData());
            UpdatePlayerHp(Pkt->m_id, Pkt->m_hp, Pkt->m_damage);
            break;
        }
        case PKT_S2C_PLAYER_DEATH:
        {
			const sc_packet_player_death* Pkt =
				reinterpret_cast<const sc_packet_player_death*>(RecvBuffer.GetData());
			HandlePlayerDeath(Pkt->m_id);
			break;
        }
        case PKT_S2C_PLAYER_RESPAWN:
		{
			const sc_packet_player_respawn* Pkt =
				reinterpret_cast<const sc_packet_player_respawn*>(RecvBuffer.GetData());
			HandlePlayerRespawn(Pkt->m_id, FVector(Pkt->m_x, Pkt->m_y, Pkt->m_z), Pkt->m_hp);
			break;
		}
        case PKT_S2C_YOUR_ID:
        {
            const sc_packet_your_id* Pkt = reinterpret_cast<const sc_packet_your_id*>(RecvBuffer.GetData());
            MyId = Pkt->m_id;
            break;
        }
        case PKT_S2C_TERRAIN_EDIT:
        {
            const sc_packet_terrain_edit* Pkt =
                reinterpret_cast<const sc_packet_terrain_edit*>(RecvBuffer.GetData());
            HandleTerrainEdit(Pkt);
            break;
        }
        case PKT_S2C_DEPOSIT_ADD:
        {
            HandleDepositAdd(*reinterpret_cast<const sc_packet_deposit_add*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_PIECE_ABSORB:
        {
            HandlePieceAbsorb(*reinterpret_cast<const sc_packet_piece_absorb*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_GAUGE:
        {
            HandleGauge(*reinterpret_cast<const sc_packet_gauge*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_OBJECT_ADD:
        {
            if (Header->m_size == sizeof(sc_packet_object_add))
                HandleObjectAdd(*reinterpret_cast<const sc_packet_object_add*>(RecvBuffer.GetData()));
            else
                UE_LOG(LogTemp, Error, TEXT("[Object] object_add 크기 불일치 (받음 %d, 예상 %d) - 서버와 공용 헤더 버전이 다름"),
                    Header->m_size, (int32)sizeof(sc_packet_object_add));
            break;
        }
        case PKT_S2C_OBJECT_MOVE:
        {
            HandleObjectMove(*reinterpret_cast<const sc_packet_object_move*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_OBJECT_REMOVE:
        {
            HandleObjectRemove(*reinterpret_cast<const sc_packet_object_remove*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_OBJECT_HOLD:
        {
            HandleObjectHold(*reinterpret_cast<const sc_packet_object_hold*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_CRAFT_RESULT:
        {
            HandleCraftResult(*reinterpret_cast<const sc_packet_craft_result*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_MODULE_ATTACH:
        {
            if (Header->m_size >= sizeof(sc_packet_module_attach))
                HandleModuleAttach(*reinterpret_cast<const sc_packet_module_attach*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_MOUNT_RESULT:
        {
            if (Header->m_size >= sizeof(sc_packet_mount_result))
                HandleMountResult(*reinterpret_cast<const sc_packet_mount_result*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_CABLE:
        {
            if (Header->m_size >= sizeof(sc_packet_cable))
                HandleCable(*reinterpret_cast<const sc_packet_cable*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_CABLE_HOLD:
        {
            if (Header->m_size >= sizeof(sc_packet_cable_hold))
                HandleCableHold(*reinterpret_cast<const sc_packet_cable_hold*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_CABLE_DRAG:
        {
            if (Header->m_size >= sizeof(sc_packet_cable_drag))
                HandleCableDrag(*reinterpret_cast<const sc_packet_cable_drag*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_POWER_STATE:
        {
            if (Header->m_size >= sizeof(sc_packet_power_state))
                HandlePowerState(*reinterpret_cast<const sc_packet_power_state*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_PROCESS_STATE:
        {
            if (Header->m_size >= sizeof(sc_packet_process_state))
                HandleProcessState(*reinterpret_cast<const sc_packet_process_state*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_PLAYER_POWER:
        {
            if (Header->m_size >= sizeof(sc_packet_player_power))
                HandlePlayerPower(*reinterpret_cast<const sc_packet_player_power*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_SLOT:
        {
            if (Header->m_size >= sizeof(sc_packet_slot))
                HandleSlot(*reinterpret_cast<const sc_packet_slot*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_MOVE_RESULT:
        {
            if (Header->m_size >= sizeof(sc_packet_move_result))
                HandleMoveResult(*reinterpret_cast<const sc_packet_move_result*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_GROUND_ITEM_ADD:
        {
            if (Header->m_size >= sizeof(sc_packet_ground_item_add))
                HandleGroundItemAdd(*reinterpret_cast<const sc_packet_ground_item_add*>(RecvBuffer.GetData()));
            break;
        }
        case PKT_S2C_GROUND_ITEM_REMOVE:
        {
            if (Header->m_size >= sizeof(sc_packet_ground_item_remove))
                HandleGroundItemRemove(*reinterpret_cast<const sc_packet_ground_item_remove*>(RecvBuffer.GetData()));
            break;
        }
        default:
            break;
        }

        RecvBuffer.RemoveAt(0, Header->m_size);
    }
}

void UNetSyncComponent::TickComponent(float DeltaTime, ELevelTick TickType,
    FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

    UpdateFragments(DeltaTime);
    ReceiveFromServer();
    InterpolateRemotePlayers(DeltaTime);
    InterpolateMonsters(DeltaTime);
    TickModule(DeltaTime);
}

void UNetSyncComponent::AddPlayer(int32 Id, int32 Visual, const FVector& Location, const FRotator& Rotation)
{
    UE_LOG(LogTemp, Warning, TEXT("ADDPLAYER CALLED id=%d visual=%d"), Id, Visual);

    if (Id == MyId) return;                     // 내 자신은 스폰하지 않는다
    if (RemotePlayers.Contains(Id)) return;     // 중복 방어

    if (!VisualClasses.IsValidIndex(Visual))
    {
        UE_LOG(LogTemp, Warning, TEXT("NetSync: visual %d not registered, using 0"), Visual);
        Visual = 0;
    }
    if (!VisualClasses.IsValidIndex(Visual) || !VisualClasses[Visual])
    {
        UE_LOG(LogTemp, Error, TEXT("NetSync: VisualClasses is empty. Set it in the editor."));
        return;
    }

    FActorSpawnParameters Params;
    // 시작 위치가 겹쳐도 스폰이 조용히 실패하지 않도록.
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    AActor* NewActor = GetWorld()->SpawnActor<AActor>(
        VisualClasses[Visual], Location, Rotation, Params);

    if (NewActor)
    {
        RemotePlayers.Add(Id, NewActor);
        TargetLocations.Add(Id, Location);
        TargetRotations.Add(Id, Rotation);
        UE_LOG(LogTemp, Log, TEXT("NetSync: player %d spawned"), Id);
    }
    else
    {
        UE_LOG(LogTemp, Error, TEXT("NetSync: SpawnActor FAILED for id %d"), Id);
    }
}

void UNetSyncComponent::UpdatePosition(int32 Id, const FVector& Location, const FRotator& Rotation)
{
    if (Id == MyId) return;

    // 여기서 바로 SetActorLocation 하면 30Hz 계단이 그대로 보인다.
    // 목표만 갱신하고 실제 이동은 InterpolateRemotePlayers()가 매 프레임 처리.
    if (RemotePlayers.Contains(Id))
    {
        TargetLocations.Add(Id, Location);
        TargetRotations.Add(Id, Rotation);
    }
    // ADD_PLAYER보다 POSITION이 먼저 도착하는 경우가 실제로 있다. 그냥 버린다.
}

void UNetSyncComponent::RemovePlayer(int32 Id)
{
    if (AActor** Found = RemotePlayers.Find(Id))
    {
        if (IsValid(*Found))
        {
            (*Found)->Destroy();
        }
        RemotePlayers.Remove(Id);
        TargetLocations.Remove(Id);
        UE_LOG(LogTemp, Log, TEXT("NetSync: player %d removed"), Id);
    }
}



void UNetSyncComponent::AddMonster(int32 Id, uint8 MonsterType, const FVector& Location, int32 Hp)
{
    if (Monsters.Contains(Id)) return;   // 이미 스폰된 몬스터면 중복 스폰 방지 (재접속 시 스폰 패킷 다시 받는 경우 등)

    int32 VisualIndex = MonsterType;
    if (!MonsterVisualClasses.IsValidIndex(VisualIndex))
    {
        UE_LOG(LogTemp, Warning, TEXT("NetSync: monster type %d not registered, using 0"), MonsterType);
        VisualIndex = 0;
    }
    if (!MonsterVisualClasses.IsValidIndex(VisualIndex) || !MonsterVisualClasses[VisualIndex])
    {
        UE_LOG(LogTemp, Error, TEXT("NetSync: MonsterVisualClasses is empty. Set it in the editor."));
        return;
    }

    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    AActor* NewActor = GetWorld()->SpawnActor<AActor>(
        MonsterVisualClasses[VisualIndex], Location, FRotator::ZeroRotator, Params);

    if (NewActor)
    {
        Monsters.Add(Id, NewActor);
        MonsterTargetLocations.Add(Id, Location);

        // 스폰된 액터가 AEnemyCharacter라면 서버 id와 초기 HP를 심어준다.
        // (공격할 때 어떤 몬스터인지, HP 갱신 이벤트를 어디로 보낼지 이걸로 찾는다)
        if (AEnemyCharacter* Enemy = Cast<AEnemyCharacter>(NewActor))
        {
            Enemy->EnemyId = Id;
            Enemy->MaxHp = Hp;
            Enemy->CurrentHp = Hp;
        }

        UE_LOG(LogTemp, Log, TEXT("NetSync: monster %d spawned (type %d, hp %d)"), Id, MonsterType, Hp);
        UE_LOG(LogTemp, Log, TEXT("NetSync: monster %f, %f, %f"), Location.X, Location.Y, Location.Z);
    }
    else
    {
        UE_LOG(LogTemp, Error, TEXT("NetSync: SpawnActor FAILED for monster %d"), Id);
    }
}

void UNetSyncComponent::UpdateMonsterPosition(int32 Id, const FVector& Location)
{
    // ADD보다 POSITION이 먼저 오는 경우와 동일하게, 스폰이 아직 안 된 몬스터면 그냥 버린다.
    if (Monsters.Contains(Id))
    {
        MonsterTargetLocations.Add(Id, Location);
    }
}

void UNetSyncComponent::UpdateMonsterHp(int32 Id, int32 NewHp)
{
    if (AActor** Found = Monsters.Find(Id))
    {
        if (AEnemyCharacter* Enemy = Cast<AEnemyCharacter>(*Found))
        {
            const int32 PreviousHp = Enemy->CurrentHp;
            Enemy->CurrentHp = NewHp;
            Enemy->OnHpChanged(NewHp, PreviousHp);
        }
    }
}

void UNetSyncComponent::RemoveMonster(int32 Id)
{
    if (AActor** Found = Monsters.Find(Id))
    {
        if (IsValid(*Found))
        {
            if (AEnemyCharacter* Enemy = Cast<AEnemyCharacter>(*Found))
            {
                // 사망 연출(애니메이션/파티클)과 실제 Destroy 타이밍은
                // AEnemyCharacter::Die 쪽(블루프린트에서 오버라이드 가능)에 맡긴다.
                Enemy->Die();
            }
            else
            {
                (*Found)->Destroy();
            }
        } 

        Monsters.Remove(Id);
        MonsterTargetLocations.Remove(Id);
        UE_LOG(LogTemp, Log, TEXT("NetSync: monster %d removed (died)"), Id);
    }
}

void UNetSyncComponent::HandleMonsterAttack(int32 MonsterId, int32 TargetPlayerId)
{
    
    // 실제 애니메이션/이펙트/피격 반응은 이 델리게이트를 구독하는 쪽(Blueprint 등)에서 처리.
    OnMonsterAttack.Broadcast(MonsterId, TargetPlayerId);

    // 해당 몬스터 인스턴스를 찾아서 공격 이벤트 직접 호출 -> 애니메이션 재생
    if (AActor** Found = Monsters.Find(MonsterId))
    {
        if (AEnemyCharacter* Enemy = Cast<AEnemyCharacter>(*Found))
        {
            if (Enemy->CurrentHp <= 0)
            {
                Enemy->Die();   // 이미 죽은 몬스터가 공격 이벤트를 받으면 그냥 Die() 호출
                return;
            }

            Enemy->OnAttack(TargetPlayerId);
        }
    }

    UE_LOG(LogTemp, Log, TEXT("NetSync: monster %d attacked player %d"), MonsterId, TargetPlayerId);
}

void UNetSyncComponent::SpawnRemoteFireCosmetic(const FVector& MuzzleLocation, const FVector& Direction)
{
    UE_LOG(LogTemp, Warning, TEXT("SpawnRemoteFireCosmetic called"));   // 임시
    if (!RemoteFireProjectileClass)
    {
        return;
    }

    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    AProjectile* Cosmetic = GetWorld()->SpawnActor<AProjectile>(
        RemoteFireProjectileClass, MuzzleLocation, Direction.Rotation(), Params);

    // ShooterCharacter를 일부러 안 채운다 - 이 연출용 총알은 무엇에 맞아도
    // 서버에 공격 보고를 하지 않는다 (원래 쏜 사람이 이미 보고했으므로 중복 방지).
}

void UNetSyncComponent::UpdatePlayerHp(int32 Id, int32 NewHp, float Damage)
{
    if (Id == MyId)
    {
        if (AMyCharacter* Ch = Cast<AMyCharacter>(GetOwner()))
        {
            const int32 PreviousHp = Ch->CurrentHp;
            Ch->CurrentHp = NewHp;   // 서버 값 그대로 반영
            Ch->PlayerHpChanged(NewHp, PreviousHp);
        }
    }
}

void UNetSyncComponent::HandleItemChange(const sc_packet_item_change& Pkt)
{
    if (Pkt.m_item >= ITEM_COUNT) return;
    Inventory[Pkt.m_item] = Pkt.m_total;
    OnItemChanged.Broadcast(Pkt.m_item, Pkt.m_delta, Pkt.m_total);
}

// 가방 24칸 중 그 아이템이 든 칸 수 (칸마다 1개)
int32 UNetSyncComponent::GetItemCount(int32 ItemId) const
{
    int32 N = 0;
    for (const FItemSlotInfo& S : InventorySlots)
        if (S.ItemId == ItemId) ++N;
    return N;
}

int32 UNetSyncComponent::GetItemCountByRow(const FDataTableRowHandle& Row) const
{
    const FItemRow* R = Row.GetRow<FItemRow>(TEXT("GetItemCountByRow"));
    return R ? GetItemCount(R->ItemId) : 0;
}

bool UNetSyncComponent::FindItemRow(int32 ItemId, FItemRow& OutRow) const
{
    if (!ItemTable) return false;
    for (const auto& Pair : ItemTable->GetRowMap())
    {
        const FItemRow* R = reinterpret_cast<const FItemRow*>(Pair.Value);
        if (R->ItemId == ItemId) { OutRow = *R; return true; }
    }
    return false;
}

// 가방의 소형 용기들에 든 흙 비율 (용기가 없으면 0)
float UNetSyncComponent::GetSoilRatio() const
{
    int32 Soil = 0, Cap = 0;
    for (const FItemSlotInfo& S : InventorySlots)
    {
        if (S.ItemId != ITEM_SMALL_CANISTER) continue;
        Soil += S.Value;
        Cap += SOIL_CAPACITY;
    }
    return Cap > 0 ? (float)Soil / Cap : 0.f;
}

void UNetSyncComponent::ValidateItemTable() const
{
    if (!ItemTable) { UE_LOG(LogTemp, Error, TEXT("[Item] ItemTable 미지정")); return; }

    TSet<int32> Found;
    for (const auto& Pair : ItemTable->GetRowMap())
        Found.Add(reinterpret_cast<const FItemRow*>(Pair.Value)->ItemId);

    for (int32 i = 0; i < ITEM_COUNT; ++i)
        if (!Found.Contains(i))
            UE_LOG(LogTemp, Error, TEXT("[Item] DT_Items에 ItemId %d 행이 없음"), i);
}

void UNetSyncComponent::HandlePlayerDeath(int32 Id)
{
    if (Id == MyId)
    {
        if (ACharacter* Ch = Cast<ACharacter>(GetOwner()))
        {
            Ch->GetCharacterMovement()->DisableMovement();   // 이동 정지
        }
    }
}

void UNetSyncComponent::HandlePlayerRespawn(int32 Id, const FVector& Location, float Hp)
{
    if (Id == MyId)
    {
        // 내 캐릭터 부활
        if (AMyCharacter* Ch = Cast<AMyCharacter>(GetOwner()))
        {
            Ch->SetActorLocation(Location);
            Ch->GetCharacterMovement()->SetMovementMode(MOVE_Walking);   // 이동 복구
            Ch->CurrentHp = Hp;
			Ch->PlayerHpChanged(Hp, 100.0f);   // HP UI 갱신
        }
    }
    else
    {
        // 원격 플레이어 부활
        if (AActor** Found = RemotePlayers.Find(Id))
        {
            if (IsValid(*Found))
            {
                (*Found)->SetActorLocation(Location);
                TargetLocations.Add(Id, Location);   // 보간 목표도 갱신 (안 하면 이전 위치로 되돌아감)
            }
        }
    }
}

void UNetSyncComponent::InterpolateRemotePlayers(float DeltaTime)
{
    for (const TPair<int32, FVector>& Pair : TargetLocations)
    {
        AActor** Found = RemotePlayers.Find(Pair.Key);
        if (!Found || !IsValid(*Found))
        {
            continue;
        }

        const FVector Current = (*Found)->GetActorLocation();
        const FVector Next = FMath::VInterpTo(Current, Pair.Value, DeltaTime, InterpSpeed);
        (*Found)->SetActorLocation(Next);

        const FVector Velocity = (Next - Current) / DeltaTime;

        if (ACharacter* RemoteChar = Cast<ACharacter>(*Found))
        {
            if (UCharacterMovementComponent* Move = RemoteChar->GetCharacterMovement())
            {
                Move->Velocity = Velocity;
            }

            if (const FRotator* TargetRot = TargetRotations.Find(Pair.Key))
            {
                const FRotator Current2 = RemoteChar->GetActorRotation();

                FRotator YawOnly(0.0f, TargetRot->Yaw, 0.0f);

                FRotator Smooth = FMath::RInterpTo(Current2, *TargetRot, DeltaTime, RotationInterpSpeed);
                Smooth.Pitch = 0.0f;   // 보간 중간값도 확실히 막기
                Smooth.Roll = 0.0f;
                RemoteChar->SetActorRotation(Smooth);
            }
        }
    }
}

void UNetSyncComponent::InterpolateMonsters(float DeltaTime)
{
    for (const TPair<int32, FVector>& Pair : MonsterTargetLocations)
    {
        AActor** Found = Monsters.Find(Pair.Key);
        if (!Found || !IsValid(*Found)) continue;

        AActor* MonsterChar = *Found;
        const FVector Current = MonsterChar->GetActorLocation();

        // 서버 위치 → 위쪽 방향 (행성 중심 = 원점)
        const FVector Up = Pair.Value.GetSafeNormal();

        // 서버가 발바닥 위치를 보내면 반높이만큼 올린다. 몸 중심을 보내면 0.
        float FeetOffset = 0.f;
        if (bMonsterPosIsFeet)
            if (ACharacter* C = Cast<ACharacter>(MonsterChar))
                FeetOffset = C->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();

        const FVector Target = Pair.Value + Up * FeetOffset;

        const FVector NewLoc = FMath::VInterpTo(Current, Target, DeltaTime, MonsterInterpSpeed);

        // 회전: 위쪽은 행성 바깥, 앞쪽은 이동 방향(표면에 투영)
        FVector Fwd = FVector::VectorPlaneProject(Target - Current, Up);
        if (Fwd.IsNearlyZero(1.0f))
            Fwd = FVector::VectorPlaneProject(MonsterChar->GetActorForwardVector(), Up);

        const FQuat Goal = FRotationMatrix::MakeFromZX(Up, Fwd).ToQuat();
        const FQuat Smooth = FQuat::Slerp(MonsterChar->GetActorQuat(), Goal,
            FMath::Clamp(DeltaTime * 8.f, 0.f, 1.f));

        MonsterChar->SetActorLocationAndRotation(NewLoc, Smooth, false);

        // 애니메이션용 속도
        if (ACharacter* Ch = Cast<ACharacter>(MonsterChar))
            Ch->GetCharacterMovement()->Velocity = (NewLoc - Current) / DeltaTime;
    }
}


// ===================== 시설 / 제작 =====================

// 서버의 위치 + X축 + Z축 → 언리얼 트랜스폼
static FTransform MakeObjTransform(const obj_transform_net& T)
{
    const FVector X(T.m_xx, T.m_xy, T.m_xz);
    const FVector Z(T.m_zx, T.m_zy, T.m_zz);
    return FTransform(FRotationMatrix::MakeFromZX(Z, X).ToQuat(), FVector(T.m_x, T.m_y, T.m_z));
}

void UNetSyncComponent::HandleObjectAdd(const sc_packet_object_add& Pkt)
{
    UE_LOG(LogTemp, Warning, TEXT("[Object] 수신 id=%d type=%d"), Pkt.m_id, Pkt.m_obj_type);

    if (PlacedObjects.Contains(Pkt.m_id)) return;

    FObjectRow Row;
    if (!FindObjectRow(Pkt.m_obj_type, Row) || !Row.ActorClass)
    {
        UE_LOG(LogTemp, Error, TEXT("[Object] 종류 %d 의 ActorClass 없음 (DT_Objects 확인)"), Pkt.m_obj_type);
        return;
    }

    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    APlacedObject* Obj = GetWorld()->SpawnActor<APlacedObject>(Row.ActorClass, MakeObjTransform(Pkt.m_t), Params);
    if (!Obj) return;

    Obj->ObjectId = Pkt.m_id;
    Obj->ObjectType = Pkt.m_obj_type;
    Obj->HolderId = Pkt.m_holder;
    Obj->InitSlotsFromSpec();
    PlacedObjects.Add(Pkt.m_id, Obj);

    // 장착된 모듈이면 부모 슬롯에 붙인다 (서버는 부모를 먼저 보낸다)
    if (Pkt.m_parent != NO_PARENT)
        AttachToSlot(Obj, Pkt.m_parent, Pkt.m_slot);
    else
        Obj->OnAttachChanged(false);

    UE_LOG(LogTemp, Warning, TEXT("[Object] 스폰 완료 id=%d 위치=%s"), Pkt.m_id, *Obj->GetActorLocation().ToString());
}

void UNetSyncComponent::HandleObjectMove(const sc_packet_object_move& Pkt)
{
    if (Pkt.m_holder == MyId) return;      // 내가 끄는 중이면 내 화면이 기준

    if (APlacedObject** Found = PlacedObjects.Find(Pkt.m_id))
    {
        APlacedObject* Obj = *Found;
        if (!IsValid(Obj)) return;

        // 땅에 놓인 것으로 확정 -> 혹시 붙어 있으면 뗀다
        if (Obj->IsAttached() && Pkt.m_holder == NO_HOLDER) DetachFromSlot(Obj);

        Obj->HolderId = Pkt.m_holder;
        Obj->SetActorTransform(MakeObjTransform(Pkt.m_t));      // 장착된 모듈은 붙어 있어서 같이 움직인다
        if (Pkt.m_holder == NO_HOLDER)
            UE_LOG(LogTemp, Warning, TEXT("[Object] 위치 확정 id=%d 위치=%s"), Pkt.m_id, *Obj->GetActorLocation().ToString());
    }
}

void UNetSyncComponent::HandleObjectRemove(const sc_packet_object_remove& Pkt)
{
    if (DragObjectId == Pkt.m_id && DragMode != EDragMode::None) EndDrag();
    RemoveCablesOf(Pkt.m_id);

    if (APlacedObject** Found = PlacedObjects.Find(Pkt.m_id))
    {
        if (IsValid(*Found)) (*Found)->Destroy();
        PlacedObjects.Remove(Pkt.m_id);
    }
}

void UNetSyncComponent::HandleObjectHold(const sc_packet_object_hold& Pkt)
{
    APlacedObject* Obj = FindObjectById(Pkt.m_id);
    if (!Obj) return;

    // 내 잡기 요청의 답: 첫 hold가 나면 성공, 아니면 실패
    if (DragMode == EDragMode::PendingObject && Pkt.m_id == DragObjectId)
    {
        if (Pkt.m_holder == MyId) BeginObjectGrab(Obj);
        else                       EndDrag();
    }
    // 내가 끌던 것이 놓임으로 확정
    else if (DragMode == EDragMode::Object && Pkt.m_id == DragObjectId && Pkt.m_holder != MyId)
    {
        EndDrag();
    }

    Obj->HolderId = Pkt.m_holder;
    if (Pkt.m_holder == NO_HOLDER) Obj->SetActorEnableCollision(true);
    Obj->OnHoldChanged(Pkt.m_holder);
}

void UNetSyncComponent::HandleCraftResult(const sc_packet_craft_result& Pkt)
{
    OnCraftResult.Broadcast(Pkt.m_recipe, Pkt.m_result, Pkt.m_object_id);
}

TArray<FRecipeInfo> UNetSyncComponent::GetRecipesForStation(int32 StationType) const
{
    TArray<FRecipeInfo> Out;
    for (int32 i = 0; i < RECIPE_COUNT; ++i)
    {
        const Recipe& R = RECIPES[i];
        if (R.station != StationType) continue;

        FRecipeInfo Info;
        Info.RecipeId = R.id;
        Info.StationType = R.station;
        Info.OutputKind = R.output_kind;
        Info.OutputType = R.output;
        for (int32 k = 0; k < R.num_inputs; ++k)
        {
            FRecipeInputInfo In;
            In.ItemId = R.inputs[k].item;
            In.Count = R.inputs[k].count;
            Info.Inputs.Add(In);
        }
        Out.Add(Info);
    }
    return Out;
}

bool UNetSyncComponent::CanCraftAt(int32 PrinterId, int32 RecipeId) const
{
    if (RecipeId < 0 || RecipeId >= RECIPE_COUNT) return false;
    if (PrinterId == BACKPACK_STATION_ID) return CanCraft(RecipeId);

    const APlacedObject* Printer = FindObjectById(PrinterId);
    if (!CanUseFacility(Printer) || Printer->ProcessState != PROC_IDLE) return false;

    const Recipe& R = RECIPES[RecipeId];
    if (R.station != Printer->ObjectType) return false;
    for (int32 i = 0; i < R.num_inputs; ++i)
    {
        int32 Have = GetItemCount(R.inputs[i].item);
        for (const FItemSlotInfo& S : Printer->InSlots)
            if (S.ItemId == R.inputs[i].item) ++Have;
        if (Have < R.inputs[i].count) return false;
    }
    return true;
}

bool UNetSyncComponent::CanUseFacility(const APlacedObject* Obj) const
{
    if (!IsValid(Obj) || Obj->HolderId != NO_HOLDER) return false;
    return Obj->GetTier() == 0 || Obj->IsAttached();
}

bool UNetSyncComponent::GetRecipeOutputInfo(const FRecipeInfo& Info, FText& OutName, UTexture2D*& OutIcon) const
{
    OutIcon = nullptr;
    if (Info.OutputKind == OUT_ITEM)
    {
        FItemRow Row;
        if (!FindItemRow(Info.OutputType, Row)) return false;
        OutName = Row.DisplayName;
        OutIcon = Row.Icon;
        return true;
    }
    FObjectRow Row;
    if (!FindObjectRow(Info.OutputType, Row)) return false;
    OutName = Row.DisplayName;
    OutIcon = Row.Icon;
    return true;
}

bool UNetSyncComponent::CanCraft(int32 RecipeId) const
{
    if (RecipeId < 0 || RecipeId >= RECIPE_COUNT) return false;

    const Recipe& R = RECIPES[RecipeId];
    for (int32 i = 0; i < R.num_inputs; ++i)
        if (GetItemCount(R.inputs[i].item) < R.inputs[i].count) return false;
    return true;
}

void UNetSyncComponent::RequestCraft(int32 PrinterId, int32 RecipeId)
{
    if (RecipeId < 0 || RecipeId >= RECIPE_COUNT) return;

    // 프린터는 넣는 칸의 재료가 레시피와 정확히 같아야 시작된다 -> 먼저 칸을 맞춰 둔다
    // 같은 소켓으로 순서대로 가므로 서버는 옮기기를 다 처리한 뒤 제작 요청을 받는다
    if (PrinterId != BACKPACK_STATION_ID)
    {
        APlacedObject* Printer = FindObjectById(PrinterId);
        if (!CanUseFacility(Printer))
        {
            UE_LOG(LogTemp, Warning, TEXT("[Craft] 프린터가 플랫폼에 꽂혀 있지 않아 제작할 수 없음"));
            OnCraftResult.Broadcast(RecipeId, CRAFT_NOT_ACTIVE, -1);
            return;
        }
        if (Printer->ProcessState == PROC_IDLE)
            FillPrinterForRecipe(Printer, RecipeId);
    }

    cs_packet_craft P{};
    P.m_size = sizeof(P);
    P.m_type = PKT_C2S_CRAFT;
    P.m_printer_id = PrinterId;
    P.m_recipe = static_cast<unsigned char>(RecipeId);
    SendPacket(P);
}

void UNetSyncComponent::RequestCraftCancel(int32 PrinterId)
{
    cs_packet_craft_cancel P{};
    P.m_size = sizeof(P);
    P.m_type = PKT_C2S_CRAFT_CANCEL;
    P.m_printer_id = PrinterId;
    SendPacket(P);
}

void UNetSyncComponent::SendRaw(const void* Data, int32 Size)
{
    if (!Socket) return;
    int32 Sent = 0;
    if (!Socket->Send(static_cast<const uint8*>(Data), Size, Sent) || Sent != Size)
        UE_LOG(LogTemp, Warning, TEXT("NetSyncComponent: send failed (%d/%d)"), Sent, Size);
}

APlacedObject* UNetSyncComponent::FindObjectById(int32 ObjectId) const
{
    APlacedObject* const* Found = PlacedObjects.Find(ObjectId);
    return (Found && IsValid(*Found)) ? *Found : nullptr;
}

bool UNetSyncComponent::FindObjectRow(int32 ObjectType, FObjectRow& OutRow) const
{
    if (!ObjectTable) return false;
    for (const auto& Pair : ObjectTable->GetRowMap())
    {
        const FObjectRow* R = reinterpret_cast<const FObjectRow*>(Pair.Value);
        if (R->ObjectType == ObjectType) { OutRow = *R; return true; }
    }
    return false;
}

APlacedObject* UNetSyncComponent::TraceObject() const
{
    APawn* Pawn = Cast<APawn>(GetOwner());
    if (!Pawn) return nullptr;
    AController* C = Pawn->GetController();
    if (!C) return nullptr;

    // 카메라(화면 중앙) 방향으로 쏜다. 3인칭이라 카메라가 뒤에 있으므로 넉넉히
    FVector Eye; FRotator Rot;
    C->GetPlayerViewPoint(Eye, Rot);
    const FVector End = Eye + Rot.Vector() * (INTERACT_RANGE_CM + 1000.f);

    FHitResult Hit;
    FCollisionQueryParams Q(SCENE_QUERY_STAT(TraceObject), false, Pawn);
    if (!GetWorld()->LineTraceSingleByChannel(Hit, Eye, End, ECC_Visibility, Q)) return nullptr;

    APlacedObject* Obj = PreferAttachedModule(Cast<APlacedObject>(Hit.GetActor()), Hit.ImpactPoint);
    if (!Obj) return nullptr;

    // 사거리는 캐릭터 기준 (서버도 같은 기준으로 검사)
    if (FVector::Dist(Pawn->GetActorLocation(), Obj->GetActorLocation()) > INTERACT_RANGE_CM) return nullptr;

    // 플랫폼에 꽂히지 않은 모듈은 F로 열지 않는다
    if (!CanUseFacility(Obj)) return nullptr;
    return Obj;
}

FText UNetSyncComponent::GetCraftResultText(int32 Result) const
{
    switch (Result)
    {
    case CRAFT_OK:            return FText::FromString(TEXT("제작 시작"));
    case CRAFT_BAD_RECIPE:    return FText::FromString(TEXT("알 수 없는 레시피"));
    case CRAFT_BAD_PRINTER:   return FText::FromString(TEXT("시설을 찾을 수 없음"));
    case CRAFT_WRONG_STATION: return FText::FromString(TEXT("이 시설에서 만들 수 없음"));
    case CRAFT_TOO_FAR:       return FText::FromString(TEXT("시설에서 너무 멂"));
    case CRAFT_NO_MATERIAL:   return FText::FromString(TEXT("재료 부족"));
    case CRAFT_NO_SPACE:      return FText::FromString(TEXT("놓을 공간이 없음"));
    case CRAFT_NOT_ACTIVE:    return FText::FromString(TEXT("플랫폼에 꽂혀 있지 않거나 옮기는 중이라 사용할 수 없음"));
    case CRAFT_BUSY:          return FText::FromString(TEXT("이미 제작 중"));
    case CRAFT_NOT_RUNNING:   return FText::FromString(TEXT("제작 중이 아님"));
    default:                  return FText::FromString(TEXT("제작 실패"));
    }
}