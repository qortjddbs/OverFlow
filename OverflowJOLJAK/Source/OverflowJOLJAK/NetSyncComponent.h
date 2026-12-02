#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Inventory/ItemTypes.h"
#include "Craft/CraftTypes.h"
#include "InputCoreTypes.h"

#include "NetSyncComponent.generated.h"

class FSocket;

class AProjectile;

// 몬스터가 공격을 실행했을 때 브로드캐스트되는 델리게이트.
// AEnemyCharacter나 플레이어 쪽에서 바인딩해서 공격 애니메이션/이펙트/피격 반응 등을 처리하면 된다.
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnMonsterAttack, int32, MonsterId, int32, TargetPlayerId);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FOnItemChanged, int32, ItemId, int32, Delta, int32, Total);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnGaugeChanged, int32, ItemId, float, Ratio);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FOnCraftResult, int32, RecipeId, int32, Result, int32, ObjectId);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnMountResult, int32, Result);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnMoveResult, int32, Result);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FOnSlotChanged, int32, Kind, int32, OwnerId, int32, Slot);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnPlayerPowerChanged, float, Power, float, Rate);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnProcessChanged, int32, ObjectId, int32, State);

UCLASS(ClassGroup = (Custom), meta = (BlueprintSpawnableComponent))
class OVERFLOWJOLJAK_API UNetSyncComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNetSyncComponent();

    UPROPERTY(EditAnywhere, Category = "NetSync")
    FString ServerIP = TEXT("127.0.0.1");       // server.cpp

    UPROPERTY(EditAnywhere, Category = "NetSync")
    int32 ServerPort = 7777;                    // server.cpp

    /** m_visual 인덱스 -> 스폰할 클래스. 에디터에서 순서대로 채워넣을 것. [0]=젤다 ... */
    UPROPERTY(EditAnywhere, Category = "NetSync")
    TArray<TSubclassOf<AActor>> VisualClasses;

    /** m_monster_type 인덱스 -> 스폰할 몬스터 클래스. 예: [0]=BP_Enemy */
    UPROPERTY(EditAnywhere, Category = "NetSync")
    TArray<TSubclassOf<AActor>> MonsterVisualClasses;

    /** 원격 플레이어 보간 속도. 클수록 즉각적이고 딱딱해진다. */
    UPROPERTY(EditAnywhere, Category = "NetSync")
    float InterpSpeed = 12.0f;

    UPROPERTY(EditAnywhere, Category = "NetSync")
    float RotationInterpSpeed = 10.f;

    /** 몬스터 보간 속도. 서버 틱이 플레이어보다 느리면(10Hz 등) 값을 낮춰서 더 부드럽게 보이게 조절 가능. */
    UPROPERTY(EditAnywhere, Category = "NetSync")
    float MonsterInterpSpeed = 8.0f;

    /** 몬스터가 공격했을 때 브로드캐스트. Blueprint에서 바인딩해서 연출 처리. */
    UPROPERTY(BlueprintAssignable, Category = "NetSync")
    FOnMonsterAttack OnMonsterAttack;

    /** 내 캐릭터가 특정 몬스터를 공격했다고 서버에 알린다. 실제 데미지/사거리 판정은 서버가 함. */
    UFUNCTION(BlueprintCallable, Category = "NetSync")
    void SendAttack(const FVector& Origin, const FVector& Direction);

    UFUNCTION(BlueprintCallable, Category = "NetSync")
    void SendFireEvent(const FVector& MuzzleLocation, const FVector& Direction);

    UPROPERTY(EditAnywhere, Category = "NetSync")
    TSubclassOf<AProjectile> RemoteFireProjectileClass;


    UPROPERTY(EditAnywhere, Category = "Monster")
    bool bMonsterPosIsFeet = true;   // 서버가 발바닥 위치를 보내면 true

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Inventory")
    TObjectPtr<UDataTable> ItemTable;            // 디테일 패널에서 DT_Items 지정

    UPROPERTY(BlueprintAssignable, Category = "Inventory")
    FOnItemChanged OnItemChanged;

    UFUNCTION(BlueprintPure, Category = "Inventory")
    int32 GetItemCount(int32 ItemId) const;

    // 블루프린트에서 이름(드롭다운)으로 개수 조회
    UFUNCTION(BlueprintPure, Category = "Inventory")
    int32 GetItemCountByRow(const FDataTableRowHandle& Row) const;

    UFUNCTION(BlueprintCallable, Category = "Inventory")
    bool FindItemRow(int32 ItemId, FItemRow& OutRow) const;

    UFUNCTION(BlueprintPure, Category = "Inventory")
    float GetSoilRatio() const;


    UPROPERTY(EditAnywhere, Category = "Deposit")
    TObjectPtr<UStaticMesh> FragmentMesh;          // 파편 메시 (엔진 기본 Cube 등)

    UPROPERTY(EditAnywhere, Category = "Deposit")
    float FragmentScale = 0.1f;                    // 파편 크기 (Cube 100cm 기준 → 10cm)

    UPROPERTY(EditAnywhere, Category = "Deposit")
    float FragmentFlyTime = 0.4f;                  // 빨려 오는 시간

    UPROPERTY(EditAnywhere, Category = "Deposit")
    FName MuzzleSocketName = TEXT("Muzzle");     // 무기 메시의 발사 소켓 이름과 같게

    UPROPERTY(EditAnywhere, Category = "Deposit")
    float FragmentBurstTime = 0.12f;            // 튀어나오는 시간

    UPROPERTY(EditAnywhere, Category = "Deposit")
    float FragmentBurstDistance = 50.f;         // 튀어나오는 거리 (cm)

    UPROPERTY(EditAnywhere, Category = "Deposit")
    FName SuctionTag = TEXT("Suction");         // 흡입구 컴포넌트 태그

    UPROPERTY(BlueprintAssignable, Category = "Inventory")
    FOnGaugeChanged OnGaugeChanged;

    UFUNCTION(BlueprintPure, Category = "Inventory")
    float GetGaugeRatio(int32 ItemId) const;


    // ---------- 시설 / 제작 ----------
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Craft")
    TObjectPtr<UDataTable> ObjectTable;                 // DT_Objects

    UPROPERTY(BlueprintAssignable, Category = "Craft")
    FOnCraftResult OnCraftResult;                       // 제작 결과 (Result 0 = 성공)

    // 이 시설에서 만들 수 있는 레시피 목록
    UFUNCTION(BlueprintCallable, Category = "Craft")
    TArray<FRecipeInfo> GetRecipesForStation(int32 StationType) const;

    // 가방에 재료가 다 있는지 (가방 제작용)
    UFUNCTION(BlueprintPure, Category = "Craft")
    bool CanCraft(int32 RecipeId) const;

    // 이 프린터에서 지금 만들 수 있는지: 넣는 칸 + 가방 재료가 충분하고, 프린터가 쉬는 중
    // PrinterId = -2 면 가방 제작 (가방 재료만)
    UFUNCTION(BlueprintPure, Category = "Craft")
    bool CanCraftAt(int32 PrinterId, int32 RecipeId) const;

    // 프린터: 넣는 칸을 레시피에 맞게 자동으로 채운 뒤(필요 없는 건 가방으로, 모자란 건 가방에서) 제작 요청
    // 가방 제작: PrinterId = -2
    UFUNCTION(BlueprintCallable, Category = "Craft")
    void RequestCraft(int32 PrinterId, int32 RecipeId);

    // 레시피 결과의 이름·아이콘 (시설이면 DT_Objects, 아이템이면 DT_Items)
    UFUNCTION(BlueprintCallable, Category = "Craft")
    bool GetRecipeOutputInfo(const FRecipeInfo& Recipe, FText& OutName, UTexture2D*& OutIcon) const;

    UFUNCTION(BlueprintPure, Category = "NetSync")
    int32 GetMyId() const { return MyId; }

    // 시설을 쓸 수 있는지: 누가 잡고 있지 않고, 모듈(티어 1 이상)이면 플랫폼·거주지 슬롯에 꽂혀 있어야 한다
    UFUNCTION(BlueprintPure, Category = "Craft")
    bool CanUseFacility(const APlacedObject* Obj) const;

    UFUNCTION(BlueprintCallable, Category = "Craft")
    bool FindObjectRow(int32 ObjectType, FObjectRow& OutRow) const;

    // 화면 중앙이 가리키는 시설 (사거리 밖이거나 없으면 None)
    UFUNCTION(BlueprintCallable, Category = "Craft")
    APlacedObject* TraceObject() const;

    UFUNCTION(BlueprintPure, Category = "Craft")
    FText GetCraftResultText(int32 Result) const;

    // 제작 취소 (프린터만)
    UFUNCTION(BlueprintCallable, Category = "Craft")
    void RequestCraftCancel(int32 PrinterId);

    UFUNCTION(BlueprintPure, Category = "Craft")
    APlacedObject* FindObjectById(int32 ObjectId) const;

    UPROPERTY(BlueprintAssignable, Category = "Craft")
    FOnProcessChanged OnProcessChanged;                 // 시설 진행 상태가 바뀜 (가방 제작은 ObjectId = -2)

    // 가방 제작 진행률 0~1
    UFUNCTION(BlueprintPure, Category = "Craft")
    float GetBackpackProgress() const;


    // ---------- 끌기 / 장착 / 케이블 (NetSyncModule.cpp) ----------
    // 이 키를 누르는 동안 끈다: 포트를 보고 누르면 전선, 시설을 보고 누르면 시설. 떼면 놓기
    UPROPERTY(EditAnywhere, Category = "Module")
    FKey GrabKey = EKeys::LeftMouseButton;

    // 지금 왼쪽 버튼을 끌기에 쓰는 중이거나 잡을 수 있는 것을 보고 있음 -> 무기 발사/파기를 막는다
    UFUNCTION(BlueprintPure, Category = "Module")
    bool ShouldBlockPrimaryAction() const;

    UPROPERTY(EditAnywhere, Category = "Module")
    float PortPickRadius = 60.f;                        // 조준점에서 이 거리 안의 포트를 고른다

    UPROPERTY(EditAnywhere, Category = "Module")
    float DragHeightOffset = 0.f;                       // 끄는 동안 땅에서 띄우는 높이 (cm)

    // 플랫폼을 직접 조준하지 않았을 때 빈 칸에 달라붙는 거리 (조준점 ~ 칸, 땅 위 거리)
    // 플랫폼을 조준하면 거리와 상관없이 그 플랫폼의 빈 칸에 붙는다
    UPROPERTY(EditAnywhere, Category = "Module")
    float SnapRange = 120.f;

    // 플랫폼을 조준했을 때 맞은 지점에서 이 거리 안에 꽂힌 모듈이 있으면 플랫폼 대신 그 모듈을 고른다
    UPROPERTY(EditAnywhere, Category = "Module")
    float ChildPickRadius = 150.f;

    UPROPERTY(EditAnywhere, Category = "Module")
    FVector PlanetCenter = FVector::ZeroVector;


    // 끄는 중인지 (InstalledModuleInteractionComponent가 이 이름으로 읽어서 안내를 숨긴다)
    UPROPERTY(BlueprintReadOnly, Category = "Module")
    bool bIsDragging = false;

    UFUNCTION(BlueprintCallable, Category = "Module")
    void ToggleGrab();

    UFUNCTION(BlueprintPure, Category = "Module")
    bool IsHoldingObject() const;

    UFUNCTION(BlueprintPure, Category = "Module")
    bool IsHoldingCable() const;

    UPROPERTY(BlueprintAssignable, Category = "Module")
    FOnMountResult OnMountResult;                       // 장착/케이블 결과 (0 = 성공)

    UFUNCTION(BlueprintPure, Category = "Module")
    FText GetMountResultText(int32 Result) const;


    // ---------- 칸 / 가방 동력 ----------
    // 가방 24칸 (sc_packet_slot 기준)
    UFUNCTION(BlueprintPure, Category = "Inventory")
    TArray<FItemSlotInfo> GetInventorySlots() const { return InventorySlots; }

    // Kind: 0 가방, 1 시설 넣는 칸, 2 시설 완성 칸, 3 땅(목적지만)
    UFUNCTION(BlueprintCallable, Category = "Inventory")
    void RequestItemMove(int32 SrcKind, int32 SrcId, int32 SrcSlot, int32 DstKind, int32 DstId, int32 DstSlot);

    UFUNCTION(BlueprintPure, Category = "Inventory")
    FItemSlotInfo GetInventorySlot(int32 Index) const;

    // 가방 칸끼리 자리 바꾸기
    UFUNCTION(BlueprintCallable, Category = "Inventory")
    void RequestSwapSlots(int32 FromSlot, int32 ToSlot);

    // 가방 칸을 땅에 버리기
    UFUNCTION(BlueprintCallable, Category = "Inventory")
    void RequestDropSlot(int32 BagSlot);

    // 발전기·용광로: 가방에서 넣을 수 있는 첫 아이템을 넣는 칸에 넣는다 (넣자마자 시작)
    UFUNCTION(BlueprintCallable, Category = "Inventory")
    bool RequestInsertToFacility(int32 ObjectId);

    UFUNCTION(BlueprintPure, Category = "Inventory")
    bool CanInsertToFacility(int32 ObjectId) const;

    // 완성 칸(용광로 결과)을 가방으로
    UFUNCTION(BlueprintCallable, Category = "Inventory")
    void RequestTakeOutput(int32 ObjectId);

    UPROPERTY(BlueprintAssignable, Category = "Inventory")
    FOnSlotChanged OnSlotChanged;

    UPROPERTY(BlueprintAssignable, Category = "Inventory")
    FOnMoveResult OnMoveResult;

    UFUNCTION(BlueprintPure, Category = "Inventory")
    FText GetMoveResultText(int32 Result) const;

    UFUNCTION(BlueprintPure, Category = "Power")
    float GetPlayerPower() const;                       // 0 ~ PLAYER_POWER_MAX

    UFUNCTION(BlueprintPure, Category = "Power")
    float GetPlayerPowerRatio() const;

    UPROPERTY(BlueprintAssignable, Category = "Power")
    FOnPlayerPowerChanged OnPlayerPowerChanged;


private:
    TArray<int32> Inventory;
    void HandleItemChange(const struct sc_packet_item_change& Pkt);
    void FillPrinterForRecipe(class APlacedObject* Printer, int32 RecipeId);
    int32 FindFacilityInputInBag(const class APlacedObject* Obj) const;
    void ValidateItemTable() const;

public:
    // Op: 0 = 파기, 1 = 쌓기
    // 로컬로 파지 않고 서버에 요청만 보낸다
    void RequestTerrainEdit(uint8 Op, const FVector& CenterCm, float RadiusCm);

private:
    void HandleTerrainEdit(const struct sc_packet_terrain_edit* Pkt);
    void ApplyEditToChunk(class AVoxelWorld* World, const FIntVector& Chunk,
        uint8 Op, double Cx, double Cy, double Cz, double R);
    class AVoxelWorld* GetVoxelWorld();

    TMap<FIntVector, uint32>    TerrainVersions;   // 청크별 내 버전. 없으면 0 (= 원본 지형)
    TSet<FIntVector>            StaleChunks;       // 중간 편집을 놓친 청크. 3단계에서 서버에 요청
    TWeakObjectPtr<AVoxelWorld> CachedVoxelWorld;  // 매번 찾지 않도록 저장


    double  LastEditSendTime = 0.0;
    FVector LastEditCenter = FVector(FLT_MAX);
    uint8   LastEditOp = 255;
    static constexpr double EditInterval = 0.1;   // 초당 최대 10번


    struct FDepositView
    {
        TWeakObjectPtr<class UInstancedStaticMeshComponent> ISM;
        TArray<FTransform> Pieces;     // 조각별 월드 트랜스폼
        int32 Alive = 0;
    };
    TMap<int32, FDepositView> Deposits;

    struct FFragment
    {
        TWeakObjectPtr<AActor>          Actor;
        TWeakObjectPtr<USceneComponent> Target;
        FName    Socket = NAME_None;
        FVector  Start = FVector::ZeroVector;
        FVector  Burst = FVector::ZeroVector;
        FRotator Spin = FRotator::ZeroRotator;
        float    Elapsed = 0.f;
        float    Delay = 0.f;
    };
    TArray<FFragment> Fragments;

    USceneComponent* FindSuctionPoint(AActor* Actor, FName& OutSocket) const;

    TArray<int32> Gauges;

    void HandleDepositAdd(const struct sc_packet_deposit_add& Pkt);
    void HandlePieceAbsorb(const struct sc_packet_piece_absorb& Pkt);
    void HandleGauge(const struct sc_packet_gauge& Pkt);
    void UpdateFragments(float DeltaTime);
    AActor* FindPlayerActor(int32 Id) const;


protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
        FActorComponentTickFunction* ThisTickFunction) override;

private:
    FSocket* Socket = nullptr;
    FTimerHandle SendTimerHandle;
    FTimerHandle RecvTimerHandle;
    TArray<uint8> RecvBuffer;

    // GC가 스폰한 액터를 수거해가지 않도록 UPROPERTY 필수
    UPROPERTY()
    TMap<int32, AActor*> RemotePlayers;

    // 30Hz로 띄엄띄엄 오는 좌표. 매 프레임 여기로 보간해 따라간다.
    TMap<int32, FVector> TargetLocations;
    TMap<int32, FRotator> TargetRotations;

    // 몬스터는 플레이어와 완전히 별개의 id 네임스페이스라서 맵도 따로 관리한다.
    UPROPERTY()
    TMap<int32, AActor*> Monsters;

    TMap<int32, FVector> MonsterTargetLocations;

    // 서버가 알려준 내 ID. 로그인 패킷이 생기기 전까지는 -1.
    int32 MyId = -1;

    void ConnectToServer();
    void ReceiveFromServer();
    void SendToServer(float X, float Y, float Z, float Pitch, float Yaw, float Roll);
    void SendPositionTick();

    void AddPlayer(int32 Id, int32 Visual, const FVector& Location, const FRotator& Rotation);
    void UpdatePosition(int32 Id, const FVector& Location, const FRotator& Rotation);
    void RemovePlayer(int32 Id);

    void AddMonster(int32 Id, uint8 MonsterType, const FVector& Location, int32 Hp);
    void UpdateMonsterPosition(int32 Id, const FVector& Location);
    void UpdateMonsterHp(int32 Id, int32 NewHp);
    void RemoveMonster(int32 Id);
    void HandleMonsterAttack(int32 MonsterId, int32 TargetPlayerId);
    void SpawnRemoteFireCosmetic(const FVector& MuzzleLocation, const FVector& Direction);
    void UpdatePlayerHp(int32 Id, int32 NewHp, float Damage);
    void HandlePlayerDeath(int32 Id);
    void HandlePlayerRespawn(int32 Id, const FVector& Location, float Hp);

    void InterpolateRemotePlayers(float DeltaTime);
    void InterpolateMonsters(float DeltaTime);


    UPROPERTY()
    TMap<int32, APlacedObject*> PlacedObjects;

    void HandleObjectAdd(const struct sc_packet_object_add& Pkt);
    void HandleObjectMove(const struct sc_packet_object_move& Pkt);
    void HandleObjectRemove(const struct sc_packet_object_remove& Pkt);
    void HandleObjectHold(const struct sc_packet_object_hold& Pkt);
    void HandleCraftResult(const struct sc_packet_craft_result& Pkt);

    // 패킷 보내기 공용
    void SendRaw(const void* Data, int32 Size);
    template <typename T> void SendPacket(const T& P) { SendRaw(&P, sizeof(T)); }

    // ---------- 장착 / 케이블 / 전력 / 진행 / 칸 (NetSyncModule.cpp) ----------
    void HandleModuleAttach(const struct sc_packet_module_attach& Pkt);
    void HandleMountResult(const struct sc_packet_mount_result& Pkt);
    void HandleCable(const struct sc_packet_cable& Pkt);
    void HandleCableHold(const struct sc_packet_cable_hold& Pkt);
    void HandleCableDrag(const struct sc_packet_cable_drag& Pkt);
    void HandlePowerState(const struct sc_packet_power_state& Pkt);
    void HandleProcessState(const struct sc_packet_process_state& Pkt);
    void HandlePlayerPower(const struct sc_packet_player_power& Pkt);
    void HandleSlot(const struct sc_packet_slot& Pkt);
    void HandleMoveResult(const struct sc_packet_move_result& Pkt);
    void HandleGroundItemAdd(const struct sc_packet_ground_item_add& Pkt);
    void HandleGroundItemRemove(const struct sc_packet_ground_item_remove& Pkt);

    // 모듈을 부모 플랫폼 슬롯에 붙인다 / 뗀다 (부모가 움직이면 자동으로 따라감)
    void AttachToSlot(APlacedObject* Module, int32 ParentId, int32 Slot);
    void DetachFromSlot(APlacedObject* Module);
    bool IsSlotTaken(int32 ParentId, int32 Slot, int32 ModuleTier, int32 IgnoreId) const;     // 그 모듈이 차지할 칸 중 하나라도 차 있으면 true
    bool IsPortTaken(int32 ObjId, int32 Port) const;

    // 조준
    bool AimTrace(float Range, FHitResult& OutHit, const AActor* IgnoreExtra) const;
    bool FindAimedPort(int32& OutObj, int32& OutPort, int32 ExcludeObj, bool bRequireFree) const;
    void GetAim(FVector& OutEye, FVector& OutDir) const;
    FVector ClampFromPlayer(const FVector& Point, float Range) const;
    APlacedObject* PreferAttachedModule(APlacedObject* Hit, const FVector& ImpactPoint) const;

    // 케이블 연결 상태 (그리기는 시설 블루프린트)
    struct FCableView
    {
        int32 A = -1, APort = 0, B = -1, BPort = 0;
    };
    TArray<FCableView> Cables;

    struct FHeldCableView                               // 누군가 끄는 중인 케이블 (원점으로 식별)
    {
        int32 Origin = -1, OriginPort = 0, Holder = -1;
        FVector End = FVector::ZeroVector;
    };
    TArray<FHeldCableView> HeldCables;

    void RemoveCable(int32 A, int32 APort, int32 B, int32 BPort);
    void RemoveCablesOf(int32 ObjId);
    FHeldCableView* FindHeldCable(int32 Origin, int32 OriginPort);
    void ClearHeldCable(int32 Origin, int32 OriginPort);

    // 내 끌기 상태
    enum class EDragMode : uint8 { None, PendingObject, Object, PendingCable, Cable };
    EDragMode DragMode = EDragMode::None;
    int32 DragObjectId = -1;
    int32 CableOrigin = -1;
    int32 CableOriginPort = 0;
    double PendingSince = 0.0;
    bool   bReleaseOnGrant = false;     // 서버 답을 기다리는 중에 버튼을 뗌 -> 잡히자마자 놓기
    bool   bGrabPressUsed = false;      // 이번 누름이 잡기로 쓰였음 (뗄 때까지 발사/파기 막기)
    bool   IsAimingAtGrabbable() const;
    double LastDragSendTime = 0.0;
    FVector DragPos = FVector::ZeroVector;
    FVector DragForward = FVector::ForwardVector;
    int32 SnapParent = -1;
    int32 SnapSlot = 0;

    void TickModule(float DeltaTime);
    void BeginObjectGrab(APlacedObject* Obj);
    void UpdateObjectDrag();
    void ReleaseObject();
    void UpdateCableDrag();
    void ReleaseCable();
    void EndDrag();

    // 칸 / 동력 / 가방 진행
    TArray<FItemSlotInfo> InventorySlots;

    float  PlayerPower = 0.f;
    float  PlayerPowerRate = 0.f;
    double PlayerPowerTime = 0.0;

    int32  BackpackState = 0;
    float  BackpackDone = 0.f;
    float  BackpackTotal = 0.f;
    double BackpackTime = 0.0;

    UPROPERTY()
    TMap<int32, AActor*> GroundItems;
};