// NetSyncModule.cpp — 시설 끌기·장착, 케이블, 전력, 진행, 칸 (UNetSyncComponent의 나머지 구현)
// 공용 헤더: Shared/ProtocolCraft.h, ProtocolPower.h, ProtocolItem.h
#include "NetSyncComponent.h"

#include "Craft/PlacedObject.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "../../Shared/Protocol.h"

namespace
{
    double NowSeconds(const UWorld* World)
    {
        return World ? World->GetTimeSeconds() : 0.0;
    }

    FItemSlotInfo ToSlotInfo(const item_slot_net& C)
    {
        FItemSlotInfo Info;
        Info.ItemId = (C.m_item == ITEM_NONE) ? -1 : static_cast<int32>(C.m_item);
        Info.Value = C.m_value;
        return Info;
    }

    constexpr double PENDING_TIMEOUT = 1.5;     // 잡기 요청 후 서버 답을 기다리는 시간 (초)
}


// ===================== 장착 =====================

void UNetSyncComponent::AttachToSlot(APlacedObject* Module, int32 ParentId, int32 Slot)
{
    APlacedObject* Parent = FindObjectById(ParentId);
    if (!Module || !Parent)
    {
        UE_LOG(LogTemp, Warning, TEXT("[Module] 장착 실패: 부모 %d 없음 (모듈 %d)"), ParentId, Module ? Module->ObjectId : -1);
        return;
    }

    Module->ParentId = ParentId;
    Module->SlotIndex = Slot;

    // 부모에 붙여 두면 부모가 움직일 때 같이 움직인다 (서버도 장착된 모듈의 move를 따로 보내지 않음)
    Module->AttachToActor(Parent, FAttachmentTransformRules::KeepWorldTransform);
    Module->SetActorRelativeLocation(Parent->GetModuleSlotLocalOffset(Slot, Module->GetTier()));
    Module->SetActorRelativeRotation(FRotator::ZeroRotator);

    Module->OnAttachChanged(true);
}

void UNetSyncComponent::DetachFromSlot(APlacedObject* Module)
{
    if (!Module) return;
    Module->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
    Module->ParentId = -1;
    Module->SlotIndex = -1;
    Module->OnAttachChanged(false);
}

bool UNetSyncComponent::IsSlotTaken(int32 ParentId, int32 Slot, int32 ModuleTier, int32 IgnoreId) const
{
    // 공용 규칙: 소형 1칸, 중형 2칸(이어진 칸), 대형 1칸
    const int32 First = Slot, Last = Slot + module_slot_count(static_cast<unsigned char>(ModuleTier)) - 1;
    for (const auto& Pair : PlacedObjects)
    {
        const APlacedObject* O = Pair.Value;
        if (!IsValid(O) || O->ObjectId == IgnoreId || O->ParentId != ParentId || O->SlotIndex < 0) continue;
        const int32 OFirst = O->SlotIndex;
        const int32 OLast = O->SlotIndex + module_slot_count(static_cast<unsigned char>(O->GetTier())) - 1;
        if (OFirst <= Last && First <= OLast) return true;
    }
    return false;
}

void UNetSyncComponent::HandleModuleAttach(const sc_packet_module_attach& Pkt)
{
    APlacedObject* Module = FindObjectById(Pkt.m_module);
    if (!Module) return;

    if (Pkt.m_platform == NO_PARENT) DetachFromSlot(Module);
    else                             AttachToSlot(Module, Pkt.m_platform, Pkt.m_slot);
}

void UNetSyncComponent::HandleMountResult(const sc_packet_mount_result& Pkt)
{
    // 케이블 잡기 요청이 거절됨
    if (DragMode == EDragMode::PendingCable) EndDrag();

    if (Pkt.m_result != MOUNT_OK)
        UE_LOG(LogTemp, Warning, TEXT("[Module] %s"), *GetMountResultText(Pkt.m_result).ToString());

    OnMountResult.Broadcast(Pkt.m_result);
}

FText UNetSyncComponent::GetMountResultText(int32 Result) const
{
    switch (Result)
    {
    case MOUNT_OK:              return FText::FromString(TEXT("연결됨"));
    case MOUNT_BAD_OBJECT:      return FText::FromString(TEXT("시설을 찾을 수 없음"));
    case MOUNT_NOT_MODULE:      return FText::FromString(TEXT("장착할 수 없는 시설"));
    case MOUNT_NOT_PLATFORM:    return FText::FromString(TEXT("슬롯이 없는 시설"));
    case MOUNT_BAD_SLOT:        return FText::FromString(TEXT("없는 슬롯"));
    case MOUNT_WRONG_TIER:      return FText::FromString(TEXT("슬롯 크기가 맞지 않음"));
    case MOUNT_SLOT_TAKEN:      return FText::FromString(TEXT("이미 다른 모듈이 있음"));
    case MOUNT_BAD_PORT:        return FText::FromString(TEXT("쓸 수 없는 연결부"));
    case MOUNT_PORT_TAKEN:      return FText::FromString(TEXT("이미 전선이 꽂혀 있음"));
    case MOUNT_SAME_OBJECT:     return FText::FromString(TEXT("같은 시설끼리는 연결할 수 없음"));
    case MOUNT_TOO_FAR:         return FText::FromString(TEXT("너무 멂"));
    case MOUNT_NOT_ACTIVE:      return FText::FromString(TEXT("다른 사람이 사용 중"));
    case MOUNT_ALREADY_HOLDING: return FText::FromString(TEXT("이미 다른 것을 들고 있음"));
    default:                    return FText::FromString(TEXT("실패"));
    }
}


// ===================== 케이블 =====================
// 그리기는 시설 블루프린트가 한다 (구멍에 감긴 전선을 꺼내 늘이는 연출)
// 여기서는 서버가 정한 연결 상태를 기억하고, 바뀔 때 양쪽 시설에 이벤트를 보낸다

bool UNetSyncComponent::IsPortTaken(int32 ObjId, int32 Port) const
{
    for (const FCableView& C : Cables)
        if ((C.A == ObjId && C.APort == Port) || (C.B == ObjId && C.BPort == Port)) return true;
    for (const FHeldCableView& H : HeldCables)
        if (H.Origin == ObjId && H.OriginPort == Port) return true;
    return false;
}

void UNetSyncComponent::RemoveCable(int32 A, int32 APort, int32 B, int32 BPort)
{
    for (int32 i = Cables.Num() - 1; i >= 0; --i)
    {
        const FCableView C = Cables[i];
        const bool Same = (C.A == A && C.APort == APort && C.B == B && C.BPort == BPort)
                       || (C.A == B && C.APort == BPort && C.B == A && C.BPort == APort);
        if (!Same) continue;
        Cables.RemoveAt(i);
        if (APlacedObject* OA = FindObjectById(C.A)) OA->OnCableDisconnected(C.APort);
        if (APlacedObject* OB = FindObjectById(C.B)) OB->OnCableDisconnected(C.BPort);
    }
}

void UNetSyncComponent::RemoveCablesOf(int32 ObjId)
{
    for (int32 i = Cables.Num() - 1; i >= 0; --i)
    {
        const FCableView C = Cables[i];
        if (C.A != ObjId && C.B != ObjId) continue;
        RemoveCable(C.A, C.APort, C.B, C.BPort);
    }
    for (int32 i = HeldCables.Num() - 1; i >= 0; --i)
        if (HeldCables[i].Origin == ObjId) HeldCables.RemoveAt(i);
}

UNetSyncComponent::FHeldCableView* UNetSyncComponent::FindHeldCable(int32 Origin, int32 OriginPort)
{
    return HeldCables.FindByPredicate([&](const FHeldCableView& H) { return H.Origin == Origin && H.OriginPort == OriginPort; });
}

void UNetSyncComponent::ClearHeldCable(int32 Origin, int32 OriginPort)
{
    const int32 Removed = HeldCables.RemoveAll([&](const FHeldCableView& H) { return H.Origin == Origin && H.OriginPort == OriginPort; });
    if (Removed > 0)
        if (APlacedObject* O = FindObjectById(Origin)) O->OnCableHeld(OriginPort, NO_HOLDER);
}

void UNetSyncComponent::HandleCable(const sc_packet_cable& Pkt)
{
    RemoveCable(Pkt.m_a, Pkt.m_a_port, Pkt.m_b, Pkt.m_b_port);     // 삭제, 또는 생성 전 중복 방지
    if (!Pkt.m_add) return;

    APlacedObject* A = FindObjectById(Pkt.m_a);
    APlacedObject* B = FindObjectById(Pkt.m_b);
    if (!A || !B)
    {
        UE_LOG(LogTemp, Warning, TEXT("[Cable] 양 끝 시설 없음 (%d, %d)"), Pkt.m_a, Pkt.m_b);
        return;
    }

    FCableView View;
    View.A = Pkt.m_a; View.APort = Pkt.m_a_port;
    View.B = Pkt.m_b; View.BPort = Pkt.m_b_port;
    Cables.Add(View);

    // A쪽(전선을 꺼낸 쪽)이 그리고, B쪽은 구멍이 막혔다는 것만 표시하면 된다
    A->OnCableConnected(Pkt.m_a_port, B, Pkt.m_b_port, true);
    B->OnCableConnected(Pkt.m_b_port, A, Pkt.m_a_port, false);
}

void UNetSyncComponent::HandleCableHold(const sc_packet_cable_hold& Pkt)
{
    const int32 Origin = Pkt.m_origin;
    const int32 Port = Pkt.m_origin_port;

    if (Pkt.m_holder == NO_HOLDER)
    {
        ClearHeldCable(Origin, Port);
        if (DragMode == EDragMode::Cable && CableOrigin == Origin && CableOriginPort == Port) EndDrag();
        return;
    }

    // 내 잡기 요청이 성공 (꽂힌 끝을 뽑은 경우 원점은 반대쪽이 된다)
    if (DragMode == EDragMode::PendingCable && Pkt.m_holder == MyId)
    {
        DragMode = EDragMode::Cable;
        CableOrigin = Origin;
        CableOriginPort = Port;
        LastDragSendTime = 0.0;
    }

    APlacedObject* OriginObj = FindObjectById(Origin);
    if (!OriginObj) return;

    FHeldCableView* View = FindHeldCable(Origin, Port);
    if (!View)
    {
        FHeldCableView NewView;
        NewView.Origin = Origin;
        NewView.OriginPort = Port;
        View = &HeldCables.Add_GetRef(NewView);
    }
    View->Holder = Pkt.m_holder;
    View->End = OriginObj->GetPortWorldLocation(Port);
    OriginObj->OnCableHeld(Port, Pkt.m_holder);
    OriginObj->OnCableDragged(Port, View->End);

    if (DragMode == EDragMode::Cable && bReleaseOnGrant) { bReleaseOnGrant = false; ReleaseCable(); }
}

void UNetSyncComponent::HandleCableDrag(const sc_packet_cable_drag& Pkt)
{
    FHeldCableView* View = FindHeldCable(Pkt.m_origin, Pkt.m_origin_port);
    if (!View || View->Holder == MyId) return;          // 내 케이블은 내 화면 기준
    View->End = FVector(Pkt.m_x, Pkt.m_y, Pkt.m_z);
    if (APlacedObject* O = FindObjectById(Pkt.m_origin)) O->OnCableDragged(Pkt.m_origin_port, View->End);
}


// ===================== 전력 / 진행 =====================

void UNetSyncComponent::HandlePowerState(const sc_packet_power_state& Pkt)
{
    APlacedObject* Obj = FindObjectById(Pkt.m_id);
    if (!Obj) return;

    // 비율이 바뀌면 진행 속도도 바뀌므로, 지금까지의 진행량을 확정해 두고 새 속도로 이어서 채운다
    const double Now = NowSeconds(GetWorld());
    Obj->ProcessDone += Obj->GetProcessRate() * static_cast<float>(Now - Obj->ProcessReceivedTime);
    Obj->ProcessDone = FMath::Min(Obj->ProcessDone, Obj->ProcessTotal);
    Obj->ProcessReceivedTime = Now;

    Obj->PowerState = Pkt.m_state;
    Obj->PowerRatio = Pkt.m_ratio;
    Obj->OnPowerChanged(Pkt.m_state, Pkt.m_ratio);
}

void UNetSyncComponent::HandleProcessState(const sc_packet_process_state& Pkt)
{
    const double Now = NowSeconds(GetWorld());

    if (Pkt.m_id == BACKPACK_STATION_ID)
    {
        BackpackState = Pkt.m_state;
        BackpackDone = Pkt.m_done;
        BackpackTotal = Pkt.m_total;
        BackpackTime = Now;
        OnProcessChanged.Broadcast(Pkt.m_id, Pkt.m_state);
        return;
    }

    APlacedObject* Obj = FindObjectById(Pkt.m_id);
    if (!Obj) return;

    Obj->ProcessState = Pkt.m_state;
    Obj->ProcessDetail = Pkt.m_detail;
    Obj->ProcessDone = Pkt.m_done;
    Obj->ProcessTotal = Pkt.m_total;
    Obj->ProcessReceivedTime = Now;
    Obj->OnProcessChanged(Pkt.m_state);
    OnProcessChanged.Broadcast(Pkt.m_id, Pkt.m_state);

    // 레시피 창([제작] 버튼)은 OnItemChanged에 묶여 있으므로 진행 상태가 바뀔 때도 다시 그리게 한다
    OnItemChanged.Broadcast(ITEM_RESIN, 0, GetItemCount(ITEM_RESIN));
}

float UNetSyncComponent::GetBackpackProgress() const
{
    if (BackpackTotal <= 0.f) return 0.f;
    float Done = BackpackDone;
    if (BackpackState == PROC_RUNNING)
        Done += BACKPACK_CRAFT_RATE * static_cast<float>(NowSeconds(GetWorld()) - BackpackTime);
    return FMath::Clamp(Done / BackpackTotal, 0.f, 1.f);
}

void UNetSyncComponent::HandlePlayerPower(const sc_packet_player_power& Pkt)
{
    PlayerPower = Pkt.m_power;
    PlayerPowerRate = Pkt.m_rate;
    PlayerPowerTime = NowSeconds(GetWorld());
    OnPlayerPowerChanged.Broadcast(Pkt.m_power, Pkt.m_rate);
}

float UNetSyncComponent::GetPlayerPower() const
{
    const float P = PlayerPower + PlayerPowerRate * static_cast<float>(NowSeconds(GetWorld()) - PlayerPowerTime);
    return FMath::Clamp(P, 0.f, PLAYER_POWER_MAX);
}

float UNetSyncComponent::GetPlayerPowerRatio() const
{
    return GetPlayerPower() / PLAYER_POWER_MAX;
}


// ===================== 칸 =====================

void UNetSyncComponent::HandleSlot(const sc_packet_slot& Pkt)
{
    const FItemSlotInfo Info = ToSlotInfo(Pkt.m_content);
    const int32 Slot = Pkt.m_slot;

    if (Pkt.m_kind == CONT_INVENTORY)
    {
        if (Slot < 0 || Slot >= INVENTORY_SLOTS) return;
        const int32 OldItem = InventorySlots[Slot].ItemId;
        InventorySlots[Slot] = Info;

        // 기존 UI(OnItemChanged에 묶인 가방·레시피 창)도 갱신되도록 바뀐 아이템의 개수를 알린다
        if (OldItem >= 0 && OldItem != Info.ItemId) OnItemChanged.Broadcast(OldItem, -1, GetItemCount(OldItem));
        if (Info.ItemId >= 0) OnItemChanged.Broadcast(Info.ItemId, OldItem == Info.ItemId ? 0 : 1, GetItemCount(Info.ItemId));
    }
    else if (Pkt.m_kind == CONT_OBJECT_IN || Pkt.m_kind == CONT_OBJECT_OUT)
    {
        APlacedObject* Obj = FindObjectById(Pkt.m_id);
        if (!Obj || Slot < 0 || Slot >= 32) return;

        TArray<FItemSlotInfo>& Arr = (Pkt.m_kind == CONT_OBJECT_IN) ? Obj->InSlots : Obj->OutSlots;
        if (Arr.Num() <= Slot) Arr.SetNum(Slot + 1);
        const int32 OldItem = Arr[Slot].ItemId;
        Arr[Slot] = Info;
        Obj->OnSlotsChanged();

        // 레시피 창의 [제작] 버튼 상태 갱신용 (가방 개수는 그대로 알린다)
        const int32 Changed = (Info.ItemId >= 0) ? Info.ItemId : OldItem;
        if (Changed >= 0) OnItemChanged.Broadcast(Changed, 0, GetItemCount(Changed));
    }
    else return;

    OnSlotChanged.Broadcast(Pkt.m_kind, Pkt.m_id, Slot);
}

void UNetSyncComponent::RequestItemMove(int32 SrcKind, int32 SrcId, int32 SrcSlot, int32 DstKind, int32 DstId, int32 DstSlot)
{
    cs_packet_item_move P{};
    P.m_size = sizeof(P);
    P.m_type = PKT_C2S_ITEM_MOVE;
    P.m_src_kind = static_cast<unsigned char>(SrcKind);
    P.m_src_id = SrcId;
    P.m_src_slot = static_cast<unsigned char>(SrcSlot);
    P.m_dst_kind = static_cast<unsigned char>(DstKind);
    P.m_dst_id = DstId;
    P.m_dst_slot = static_cast<unsigned char>(DstSlot);
    SendPacket(P);
}

FItemSlotInfo UNetSyncComponent::GetInventorySlot(int32 Index) const
{
    return InventorySlots.IsValidIndex(Index) ? InventorySlots[Index] : FItemSlotInfo();
}

void UNetSyncComponent::RequestSwapSlots(int32 FromSlot, int32 ToSlot)
{
    if (FromSlot == ToSlot) return;
    RequestItemMove(CONT_INVENTORY, MyId, FromSlot, CONT_INVENTORY, MyId, ToSlot);
}

void UNetSyncComponent::RequestDropSlot(int32 BagSlot)
{
    RequestItemMove(CONT_INVENTORY, MyId, BagSlot, CONT_GROUND, 0, 0);
}

// 이 시설 넣는 칸에 들어갈 수 있는 첫 가방 칸 (없으면 -1). 서버 in_slot_accepts와 같은 규칙
int32 UNetSyncComponent::FindFacilityInputInBag(const APlacedObject* Obj) const
{
    if (!Obj) return -1;
    for (int32 i = 0; i < InventorySlots.Num(); ++i)
    {
        const int32 Item = InventorySlots[i].ItemId;
        if (Item < 0) continue;

        bool bOk = false;
        if (Obj->ObjectType == OBJ_SMALL_GENERATOR)
        {
            for (const FuelDef& F : FUELS) if (F.item == Item) bOk = true;
        }
        else if (Obj->ObjectType == OBJ_SMELTING_FURNACE)
        {
            for (const SmeltRecipe& R : SMELT_RECIPES) if (R.input == Item) bOk = true;
        }
        if (bOk) return i;
    }
    return -1;
}

bool UNetSyncComponent::CanInsertToFacility(int32 ObjectId) const
{
    const APlacedObject* Obj = FindObjectById(ObjectId);
    if (!Obj || Obj->ProcessState != PROC_IDLE || Obj->GetNumInSlots() == 0) return false;
    if (Obj->InSlots.IsValidIndex(0) && Obj->InSlots[0].ItemId >= 0) return false;
    return FindFacilityInputInBag(Obj) >= 0;
}

bool UNetSyncComponent::RequestInsertToFacility(int32 ObjectId)
{
    const APlacedObject* Obj = FindObjectById(ObjectId);
    const int32 BagSlot = FindFacilityInputInBag(Obj);
    if (BagSlot < 0) return false;
    RequestItemMove(CONT_INVENTORY, MyId, BagSlot, CONT_OBJECT_IN, ObjectId, 0);
    return true;
}

void UNetSyncComponent::RequestTakeOutput(int32 ObjectId)
{
    // 가방 칸은 서버가 앞에서부터 빈 칸을 골라 준다
    RequestItemMove(CONT_OBJECT_OUT, ObjectId, 0, CONT_INVENTORY, MyId, 255);
}

// 프린터 넣는 칸을 레시피와 똑같이 만든다
// 1) 레시피에 없는(또는 넘치는) 아이템은 가방으로 빼고  2) 모자란 재료는 가방에서 넣는다
// 서버 결과를 기다리지 않고 예상 상태(복사본)로 칸 번호를 정한다
void UNetSyncComponent::FillPrinterForRecipe(APlacedObject* Printer, int32 RecipeId)
{
    const Recipe& R = RECIPES[RecipeId];
    TArray<FItemSlotInfo> Bag = InventorySlots;
    TArray<FItemSlotInfo> In = Printer->InSlots;
    In.SetNum(FMath::Max(In.Num(), Printer->GetNumInSlots()));

    TMap<int32, int32> Need;
    for (int32 i = 0; i < R.num_inputs; ++i) Need.FindOrAdd(R.inputs[i].item) += R.inputs[i].count;

    auto FindEmpty = [](const TArray<FItemSlotInfo>& Arr) { return Arr.IndexOfByPredicate([](const FItemSlotInfo& S) { return S.ItemId < 0; }); };

    // 1) 넣는 칸 정리
    for (int32 k = 0; k < In.Num(); ++k)
    {
        const int32 Item = In[k].ItemId;
        if (Item < 0) continue;
        int32* N = Need.Find(Item);
        if (N && *N > 0) { --(*N); continue; }        // 필요한 재료 -> 그대로 둔다

        const int32 Free = FindEmpty(Bag);
        if (Free < 0) return;                         // 가방이 꽉 참 -> 서버가 CRAFT_NO_MATERIAL로 알려 줌
        RequestItemMove(CONT_OBJECT_IN, Printer->ObjectId, k, CONT_INVENTORY, MyId, Free);
        Bag[Free] = In[k];
        In[k] = FItemSlotInfo();
    }

    // 2) 모자란 재료 넣기
    for (auto& Pair : Need)
    {
        for (int32 b = 0; b < Bag.Num() && Pair.Value > 0; ++b)
        {
            if (Bag[b].ItemId != Pair.Key) continue;
            const int32 Free = FindEmpty(In);
            if (Free < 0) return;
            RequestItemMove(CONT_INVENTORY, MyId, b, CONT_OBJECT_IN, Printer->ObjectId, Free);
            In[Free] = Bag[b];
            Bag[b] = FItemSlotInfo();
            --Pair.Value;
        }
    }
}

void UNetSyncComponent::HandleMoveResult(const sc_packet_move_result& Pkt)
{
    if (Pkt.m_result != MOVE_OK)
        UE_LOG(LogTemp, Warning, TEXT("[Item] %s"), *GetMoveResultText(Pkt.m_result).ToString());
    OnMoveResult.Broadcast(Pkt.m_result);
}

FText UNetSyncComponent::GetMoveResultText(int32 Result) const
{
    switch (Result)
    {
    case MOVE_OK:           return FText::FromString(TEXT("옮김"));
    case MOVE_BAD_SOURCE:   return FText::FromString(TEXT("잘못된 칸"));
    case MOVE_BAD_TARGET:   return FText::FromString(TEXT("놓을 수 없는 곳"));
    case MOVE_EMPTY_SOURCE: return FText::FromString(TEXT("빈 칸"));
    case MOVE_TARGET_TAKEN: return FText::FromString(TEXT("이미 차 있음"));
    case MOVE_LOCKED:       return FText::FromString(TEXT("사용 중이라 뺄 수 없음"));
    case MOVE_NOT_ALLOWED:  return FText::FromString(TEXT("여기에 넣을 수 없는 아이템"));
    case MOVE_TOO_FAR:      return FText::FromString(TEXT("시설에서 너무 멂"));
    case MOVE_NO_SPACE:     return FText::FromString(TEXT("가방에 빈 칸이 없음"));
    default:                return FText::FromString(TEXT("실패"));
    }
}

void UNetSyncComponent::HandleGroundItemAdd(const sc_packet_ground_item_add& Pkt)
{
    const FVector Pos(Pkt.m_x, Pkt.m_y, Pkt.m_z);
    const FVector Up = (Pos - PlanetCenter).GetSafeNormal();
    const FRotator Rot = FRotationMatrix::MakeFromZ(Up).Rotator();

    // 같은 id가 다시 오면 위치만 갱신 (밑의 땅을 판 경우)
    if (AActor** Found = GroundItems.Find(Pkt.m_id))
    {
        if (IsValid(*Found)) (*Found)->SetActorLocationAndRotation(Pos, Rot);
        return;
    }

    UStaticMesh* Mesh = FragmentMesh;
    FItemRow Row;
    if (FindItemRow(Pkt.m_content.m_item, Row) && Row.DepositMesh) Mesh = Row.DepositMesh;
    if (!Mesh) return;

    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    AStaticMeshActor* Item = GetWorld()->SpawnActor<AStaticMeshActor>(Pos, Rot, Params);
    if (!Item) return;

    Item->SetMobility(EComponentMobility::Movable);
    Item->GetStaticMeshComponent()->SetStaticMesh(Mesh);
    Item->GetStaticMeshComponent()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Item->SetActorScale3D(FVector(DEPOSIT_PIECE_BASE_SCALE * 0.5f));
    GroundItems.Add(Pkt.m_id, Item);
}

void UNetSyncComponent::HandleGroundItemRemove(const sc_packet_ground_item_remove& Pkt)
{
    if (AActor** Found = GroundItems.Find(Pkt.m_id))
    {
        if (IsValid(*Found)) (*Found)->Destroy();
        GroundItems.Remove(Pkt.m_id);
    }
}


// ===================== 조준 =====================

void UNetSyncComponent::GetAim(FVector& OutEye, FVector& OutDir) const
{
    OutEye = FVector::ZeroVector;
    OutDir = FVector::ForwardVector;

    const APawn* Pawn = Cast<APawn>(GetOwner());
    const AController* C = Pawn ? Pawn->GetController() : nullptr;
    if (!C) return;

    FRotator Rot;
    C->GetPlayerViewPoint(OutEye, Rot);
    OutDir = Rot.Vector();
}

bool UNetSyncComponent::AimTrace(float Range, FHitResult& OutHit, const AActor* IgnoreExtra) const
{
    FVector Eye, Dir;
    GetAim(Eye, Dir);

    const AActor* Owner = GetOwner();
    // 3인칭이라 카메라가 캐릭터 뒤에 있으므로 카메라-캐릭터 거리만큼 더 쏜다
    const float Extra = Owner ? FVector::Dist(Eye, Owner->GetActorLocation()) : 0.f;

    FCollisionQueryParams Q(SCENE_QUERY_STAT(NetSyncAim), false, Owner);
    if (Owner)
    {
        TArray<AActor*> Mine;                       // 들고 있는 무기 등
        Owner->GetAttachedActors(Mine, true, true);
        Q.AddIgnoredActors(Mine);
    }
    if (IgnoreExtra)
    {
        Q.AddIgnoredActor(IgnoreExtra);
        TArray<AActor*> Children;
        IgnoreExtra->GetAttachedActors(Children, true, true);
        Q.AddIgnoredActors(Children);
    }
    return GetWorld()->LineTraceSingleByChannel(OutHit, Eye, Eye + Dir * (Range + Extra), ECC_Visibility, Q);
}

FVector UNetSyncComponent::ClampFromPlayer(const FVector& Point, float Range) const
{
    const AActor* Owner = GetOwner();
    if (!Owner) return Point;
    const FVector Me = Owner->GetActorLocation();
    const FVector D = Point - Me;
    return (D.SizeSquared() > Range * Range) ? Me + D.GetSafeNormal() * Range : Point;
}

// 플랫폼을 맞혔는데 맞은 지점 가까이에 꽂힌 모듈이 있으면 그 모듈 (플랫폼 충돌이 모듈을 덮는 경우)
APlacedObject* UNetSyncComponent::PreferAttachedModule(APlacedObject* Hit, const FVector& ImpactPoint) const
{
    if (!Hit) return nullptr;
    APlacedObject* Best = Hit;
    float BestDist = ChildPickRadius;

    // 플랫폼 기준 맞은 높이: 칸(상판) 높이보다 아래(옆면·다리)를 맞혔으면 플랫폼 자체를 고른다
    const FVector LocalImpact = Hit->GetActorTransform().InverseTransformPositionNoScale(ImpactPoint);
    for (const auto& Pair : PlacedObjects)
    {
        APlacedObject* O = Pair.Value;
        if (!IsValid(O) || O->ParentId != Hit->ObjectId) continue;
        const float SlotZ = Hit->GetModuleSlotLocalOffset(O->SlotIndex, O->GetTier()).Z;
        if (LocalImpact.Z < SlotZ - 10.f) continue;
        const float D = FVector::Dist(O->GetActorLocation(), ImpactPoint);
        if (D < BestDist) { BestDist = D; Best = O; }
    }
    return Best;
}

// 조준선에서 PortPickRadius 안의 가장 가까운 포트
bool UNetSyncComponent::FindAimedPort(int32& OutObj, int32& OutPort, int32 ExcludeObj, bool bRequireFree) const
{
    FVector Eye, Dir;
    GetAim(Eye, Dir);

    const AActor* Owner = GetOwner();
    if (!Owner) return false;
    const FVector Me = Owner->GetActorLocation();

    // 조준선의 끝: 무언가에 맞았으면 그 지점까지만 (벽 너머 포트를 잡지 않게)
    FHitResult Hit;
    const float Range = OBJECT_MOVE_RANGE_CM;
    FVector End = Eye + Dir * (Range + FVector::Dist(Eye, Me));
    if (AimTrace(Range, Hit, nullptr)) End = Hit.Location + Dir * PortPickRadius;

    float Best = PortPickRadius;
    bool bFound = false;
    for (const auto& Pair : PlacedObjects)
    {
        const APlacedObject* O = Pair.Value;
        if (!IsValid(O) || O->ObjectId == ExcludeObj || !O->CanUsePorts()) continue;
        if (O->HolderId != NO_HOLDER) continue;

        for (int32 p = 0; p < O->GetNumPorts(); ++p)
        {
            // 사양표에 위치를 아직 안 채운 포트(0,0,0)는 시설 바닥 중앙이라 시설 잡기와 겹친다 -> 고르지 않음
            if (O->GetPortLocalOffset(p).IsNearlyZero()) continue;

            const FVector PortPos = O->GetPortWorldLocation(p);
            if (FVector::DistSquared(PortPos, Me) > Range * Range) continue;
            if (bRequireFree && IsPortTaken(O->ObjectId, p)) continue;

            const float D = FMath::PointDistToSegment(PortPos, Eye, End);
            if (D < Best)
            {
                Best = D;
                OutObj = O->ObjectId;
                OutPort = p;
                bFound = true;
            }
        }
    }
    return bFound;
}


// ===================== 끌기 =====================

bool UNetSyncComponent::IsAimingAtGrabbable() const
{
    int32 O = -1, P = 0;
    if (FindAimedPort(O, P, -1, false)) return true;

    FHitResult Hit;
    if (!AimTrace(OBJECT_MOVE_RANGE_CM, Hit, nullptr)) return false;
    const APlacedObject* Target = PreferAttachedModule(Cast<APlacedObject>(Hit.GetActor()), Hit.ImpactPoint);
    return Target && !Target->IsFixed()
        && FVector::Dist(GetOwner()->GetActorLocation(), Target->GetActorLocation()) <= OBJECT_MOVE_RANGE_CM;
}

bool UNetSyncComponent::ShouldBlockPrimaryAction() const
{
    return DragMode != EDragMode::None || bGrabPressUsed || IsAimingAtGrabbable();
}

bool UNetSyncComponent::IsHoldingObject() const
{
    return DragMode == EDragMode::Object || DragMode == EDragMode::PendingObject;
}

bool UNetSyncComponent::IsHoldingCable() const
{
    return DragMode == EDragMode::Cable || DragMode == EDragMode::PendingCable;
}

void UNetSyncComponent::TickModule(float DeltaTime)
{
    APawn* Pawn = Cast<APawn>(GetOwner());
    if (!Pawn || !Pawn->IsLocallyControlled()) return;

    const double Now = NowSeconds(GetWorld());

    // 누르면 잡기, 떼면 놓기
    if (APlayerController* PC = Cast<APlayerController>(Pawn->GetController()))
    {
        if (PC->WasInputKeyJustPressed(GrabKey) && DragMode == EDragMode::None && IsAimingAtGrabbable())
        {
            bReleaseOnGrant = false;
            ToggleGrab();
            bGrabPressUsed = (DragMode != EDragMode::None);
        }

        const bool bDown = PC->IsInputKeyDown(GrabKey);
        if (!bDown)
        {
            if (DragMode == EDragMode::Object || DragMode == EDragMode::Cable) ToggleGrab();
            else if (DragMode == EDragMode::PendingObject || DragMode == EDragMode::PendingCable) bReleaseOnGrant = true;
            bGrabPressUsed = false;
        }
    }
    switch (DragMode)
    {
    case EDragMode::PendingObject:
    case EDragMode::PendingCable:
        if (Now - PendingSince > PENDING_TIMEOUT)
        {
            UE_LOG(LogTemp, Warning, TEXT("[Module] 잡기 요청에 서버 응답이 없음"));
            EndDrag();
        }
        break;
    case EDragMode::Object: UpdateObjectDrag(); break;
    case EDragMode::Cable:  UpdateCableDrag();  break;
    default: break;
    }

    bIsDragging = (DragMode != EDragMode::None);
}

void UNetSyncComponent::ToggleGrab()
{
    UE_LOG(LogTemp, Warning, TEXT("[Module] %s 키 눌림 (상태 %d)"), *GrabKey.ToString(), (int32)DragMode);
    if (!Socket) { UE_LOG(LogTemp, Warning, TEXT("[Module] 서버에 연결 안 됨")); return; }

    switch (DragMode)
    {
    case EDragMode::Object: ReleaseObject(); return;
    case EDragMode::Cable:  ReleaseCable();  return;
    case EDragMode::None:   break;
    default:                return;          // 서버 답 기다리는 중
    }

    const double Now = NowSeconds(GetWorld());

    // 1) 포트를 보고 있으면 케이블 (빈 포트 = 새 케이블, 꽂힌 포트 = 뽑아서 잡기)
    int32 Obj = -1, Port = 0;
    if (FindAimedPort(Obj, Port, -1, false))
    {
        cs_packet_cable_grab P{};
        P.m_size = sizeof(P);
        P.m_type = PKT_C2S_CABLE_GRAB;
        P.m_obj = Obj;
        P.m_port = static_cast<unsigned char>(Port);
        SendPacket(P);

        DragMode = EDragMode::PendingCable;
        CableOrigin = Obj;
        CableOriginPort = Port;
        PendingSince = Now;
        return;
    }

    // 2) 시설을 보고 있으면 시설 잡기
    FHitResult Hit;
    if (!AimTrace(OBJECT_MOVE_RANGE_CM, Hit, nullptr)) { UE_LOG(LogTemp, Warning, TEXT("[Module] 조준선에 맞은 것 없음")); return; }
    APlacedObject* Target = PreferAttachedModule(Cast<APlacedObject>(Hit.GetActor()), Hit.ImpactPoint);
    if (!Target)
    {
        UE_LOG(LogTemp, Warning, TEXT("[Module] 시설이 아님: %s (컴포넌트 %s)"),
            *GetNameSafe(Hit.GetActor()), *GetNameSafe(Hit.GetComponent()));
        return;
    }
    if (Target->IsFixed())                 { UE_LOG(LogTemp, Warning, TEXT("[Module] 잡을 수 없는 시설 (type %d)"), Target->ObjectType); return; }
    if (Target->HolderId != NO_HOLDER)     { UE_LOG(LogTemp, Warning, TEXT("[Module] 누가 잡고 있음 (%d)"), Target->HolderId); return; }
    if (FVector::Dist(GetOwner()->GetActorLocation(), Target->GetActorLocation()) > OBJECT_MOVE_RANGE_CM)
    {
        UE_LOG(LogTemp, Warning, TEXT("[Module] 15m보다 멂")); return;
    }
    UE_LOG(LogTemp, Warning, TEXT("[Module] 잡기 요청 id=%d type=%d"), Target->ObjectId, Target->ObjectType);

    cs_packet_object_grab P{};
    P.m_size = sizeof(P);
    P.m_type = PKT_C2S_OBJECT_GRAB;
    P.m_id = Target->ObjectId;
    SendPacket(P);

    DragMode = EDragMode::PendingObject;
    DragObjectId = Target->ObjectId;
    PendingSince = Now;
}

void UNetSyncComponent::BeginObjectGrab(APlacedObject* Obj)
{
    DragMode = EDragMode::Object;
    DragObjectId = Obj->ObjectId;
    DragPos = Obj->GetActorLocation();
    DragForward = Obj->GetActorForwardVector();
    LastDragSendTime = 0.0;
    SnapParent = -1;

    // 끄는 동안은 조준 트레이스에 걸리지 않게
    Obj->SetActorEnableCollision(false);

    // 답을 기다리는 사이 버튼을 뗐으면 바로 제자리에 놓는다
    if (bReleaseOnGrant) { bReleaseOnGrant = false; ReleaseObject(); }
}

void UNetSyncComponent::UpdateObjectDrag()
{
    APlacedObject* Obj = FindObjectById(DragObjectId);
    if (!Obj) { EndDrag(); return; }

    FVector Eye, Dir;
    GetAim(Eye, Dir);

    // 조준점 (땅에 맞은 지점, 안 맞으면 최대 거리) -> 캐릭터에서 15m 이내로
    FHitResult Hit;
    const bool bHit = AimTrace(OBJECT_MOVE_RANGE_CM, Hit, Obj);
    FVector Point = bHit ? Hit.ImpactPoint
                         : Eye + Dir * (OBJECT_MOVE_RANGE_CM + FVector::Dist(Eye, GetOwner()->GetActorLocation()));
    Point = ClampFromPlayer(Point, OBJECT_MOVE_RANGE_CM);

    const FVector Up = (Point - PlanetCenter).GetSafeNormal();
    Point += Up * DragHeightOffset;

    // 시설 정면이 캐릭터를 보게
    FVector Fwd = FVector::VectorPlaneProject(-Dir, Up).GetSafeNormal();
    if (Fwd.IsNearlyZero()) Fwd = Obj->GetActorForwardVector();

    // 장착할 수 있는 모듈이면 빈 칸에 붙여서 보여 준다
    //  1) 조준선이 플랫폼(또는 거기 꽂힌 모듈)에 맞으면 -> 그 플랫폼의 맞는 빈 칸 중 조준점에서 가장 가까운 칸 (거리 제한 없음)
    //  2) 아니면 -> 땅 위 거리(높이 무시)로 SnapRange 안의 가장 가까운 칸
    SnapParent = -1;
    APlacedObject* SnapTo = nullptr;
    const int32 Tier = Obj->GetTier();
    if (Tier > 0)
    {
        APlacedObject* Aimed = bHit ? Cast<APlacedObject>(Hit.GetActor()) : nullptr;
        if (Aimed && Aimed->ParentId >= 0) Aimed = FindObjectById(Aimed->ParentId);
        if (Aimed && Aimed->GetNumSlots() == 0) Aimed = nullptr;

        float Best = Aimed ? FLT_MAX : SnapRange;
        for (const auto& Pair : PlacedObjects)
        {
            APlacedObject* P = Pair.Value;
            if (!IsValid(P) || P == Obj || P->HolderId != NO_HOLDER) continue;
            if (Aimed && P != Aimed) continue;
            for (int32 s = 0; s < P->GetNumSlots(); ++s)
            {
                if (!P->CanModuleFitAt(s, Tier) || IsSlotTaken(P->ObjectId, s, Tier, Obj->ObjectId)) continue;
                const FVector Delta = P->GetModuleSlotWorldLocation(s, Tier) - Point;
                const float D = FVector::VectorPlaneProject(Delta, Up).Size();      // 높이 차이는 무시
                if (D <= Best)
                {
                    Best = D;
                    SnapTo = P;
                    SnapParent = P->ObjectId;
                    SnapSlot = s;
                }
            }
        }
    }

    if (SnapTo)
    {
        DragPos = SnapTo->GetModuleSlotWorldLocation(SnapSlot, Tier);
        DragForward = SnapTo->GetActorForwardVector();
        Obj->SetActorLocationAndRotation(DragPos, SnapTo->GetActorQuat());
    }
    else
    {
        DragPos = Point;
        DragForward = Fwd;
        Obj->SetActorLocationAndRotation(DragPos, FRotationMatrix::MakeFromZX(Up, Fwd).ToQuat());
    }

    const double Now = NowSeconds(GetWorld());
    if (Now - LastDragSendTime < OBJECT_DRAG_INTERVAL) return;
    LastDragSendTime = Now;

    cs_packet_object_drag P{};
    P.m_size = sizeof(P);
    P.m_type = PKT_C2S_OBJECT_DRAG;
    P.m_id = DragObjectId;
    P.m_x = DragPos.X;     P.m_y = DragPos.Y;     P.m_z = DragPos.Z;
    P.m_fx = DragForward.X; P.m_fy = DragForward.Y; P.m_fz = DragForward.Z;
    P.m_release = 0;
    P.m_attach_parent = NO_PARENT;
    P.m_attach_slot = 0;
    SendPacket(P);
}

void UNetSyncComponent::ReleaseObject()
{
    cs_packet_object_drag P{};
    P.m_size = sizeof(P);
    P.m_type = PKT_C2S_OBJECT_DRAG;
    P.m_id = DragObjectId;
    P.m_x = DragPos.X;     P.m_y = DragPos.Y;     P.m_z = DragPos.Z;
    P.m_fx = DragForward.X; P.m_fy = DragForward.Y; P.m_fz = DragForward.Z;
    P.m_release = 1;
    P.m_attach_parent = (SnapParent >= 0) ? SnapParent : NO_PARENT;
    P.m_attach_slot = static_cast<unsigned char>(SnapParent >= 0 ? SnapSlot : 0);
    SendPacket(P);
    UE_LOG(LogTemp, Warning, TEXT("[Module] 놓기 id=%d 위치=%s 장착대상=%d"), DragObjectId, *DragPos.ToString(), SnapParent);

    // 서버 답: 성공이면 module_attach -> hold, 실패면 mount_result -> move -> hold
    // 충돌은 hold(NO_HOLDER)를 받을 때 다시 켠다
    DragMode = EDragMode::None;
    DragObjectId = -1;
    SnapParent = -1;
    bIsDragging = false;
}

void UNetSyncComponent::UpdateCableDrag()
{
    APlacedObject* OriginObj = FindObjectById(CableOrigin);
    if (!OriginObj) { EndDrag(); return; }
    const FVector OriginPos = OriginObj->GetPortWorldLocation(CableOriginPort);

    FVector Eye, Dir;
    GetAim(Eye, Dir);

    // 빈 포트를 보고 있으면 그 포트에 붙여서 보여 준다
    FVector End;
    int32 TObj = -1, TPort = 0;
    if (FindAimedPort(TObj, TPort, CableOrigin, true))
    {
        End = FindObjectById(TObj)->GetPortWorldLocation(TPort);
    }
    else
    {
        FHitResult Hit;
        End = AimTrace(CABLE_RANGE_CM, Hit, nullptr) ? Hit.ImpactPoint : Eye + Dir * CABLE_RANGE_CM;
    }

    // 원점 포트에서 케이블 길이 이내
    const FVector D = End - OriginPos;
    if (D.SizeSquared() > CABLE_RANGE_CM * CABLE_RANGE_CM) End = OriginPos + D.GetSafeNormal() * CABLE_RANGE_CM;

    if (FHeldCableView* View = FindHeldCable(CableOrigin, CableOriginPort))
    {
        View->End = End;
        OriginObj->OnCableDragged(CableOriginPort, End);
    }

    const double Now = NowSeconds(GetWorld());
    if (Now - LastDragSendTime < CABLE_DRAG_INTERVAL) return;
    LastDragSendTime = Now;

    cs_packet_cable_drag P{};
    P.m_size = sizeof(P);
    P.m_type = PKT_C2S_CABLE_DRAG;
    P.m_x = End.X; P.m_y = End.Y; P.m_z = End.Z;
    SendPacket(P);
}

void UNetSyncComponent::ReleaseCable()
{
    int32 TObj = -1, TPort = 0;
    const bool bHasTarget = FindAimedPort(TObj, TPort, CableOrigin, true);

    cs_packet_cable_release P{};
    P.m_size = sizeof(P);
    P.m_type = PKT_C2S_CABLE_RELEASE;
    P.m_target = bHasTarget ? TObj : NO_PARENT;       // 빈 곳이면 취소 (케이블 삭제)
    P.m_port = static_cast<unsigned char>(bHasTarget ? TPort : 0);
    SendPacket(P);

    // 미리보기는 서버의 cable_hold(NO_HOLDER)를 받으면 지운다
    DragMode = EDragMode::None;
    bIsDragging = false;
}

void UNetSyncComponent::EndDrag()
{
    if (DragMode == EDragMode::Object)
        if (APlacedObject* Obj = FindObjectById(DragObjectId))
            Obj->SetActorEnableCollision(true);

    DragMode = EDragMode::None;
    DragObjectId = -1;
    SnapParent = -1;
    bIsDragging = false;
}
