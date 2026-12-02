#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "PlacedObject.generated.h"

// 칸 하나 (가방 / 시설 넣는 칸 / 완성 칸 공용)
USTRUCT(BlueprintType)
struct FItemSlotInfo
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) int32 ItemId = -1;     // -1 = 빈 칸
    UPROPERTY(BlueprintReadOnly) int32 Value = 0;       // 소형 용기면 흙 양
};

// 서버가 관리하는 시설(프린터, 발전기, 거주지, 플랫폼, 용광로)의 공통 부모
// 루트는 빈 Scene Component. 메시(스태틱/스켈레탈)와 트레이스용 충돌은 블루프린트에서 붙인다
// 슬롯·포트 위치는 공용 헤더 OBJECT_SPECS 표를 따른다 (서버와 같은 값)
UCLASS(Blueprintable)
class OVERFLOWJOLJAK_API APlacedObject : public AActor
{
    GENERATED_BODY()

public:
    APlacedObject();

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Object")
    int32 ObjectId = -1;          // 서버가 정한 id

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Object")
    int32 ObjectType = -1;        // OBJECT_TYPE

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Object")
    int32 HolderId = -1;          // 잡고 있는 플레이어 (-1 = 없음)

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Object")
    int32 ParentId = -1;          // 장착된 플랫폼 id (-1 = 땅)

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Object")
    int32 SlotIndex = -1;         // 장착된 슬롯 번호

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Object")
    TObjectPtr<USceneComponent> Root;

    // ---------- 전력 ----------
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Power")
    int32 PowerState = 0;         // POWER_STATE (0 무관, 1 꺼짐, 2 부족, 3 충분)

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Power")
    float PowerRatio = 0.f;       // 0 ~ 1

    // ---------- 진행 (제작 / 연소 / 제련) ----------
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Process")
    int32 ProcessState = 0;       // PROCESS_STATE (0 없음, 1 진행, 2 멈춤, 3 막힘)

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Process")
    int32 ProcessDetail = 0;      // 레시피 번호 / 연료·재료 아이템

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Process")
    float ProcessDone = 0.f;      // 패킷을 받은 시점의 진행량 (U)

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Process")
    float ProcessTotal = 0.f;     // 완료에 필요한 양 (U)

    double ProcessReceivedTime = 0.0;

    // ---------- 칸 ----------
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Slots")
    TArray<FItemSlotInfo> InSlots;      // 넣는 칸 (프린터 재료, 발전기 연료, 용광로 재료)

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Slots")
    TArray<FItemSlotInfo> OutSlots;     // 완성 칸 (용광로 결과)

    // ---------- 사양표 조회 ----------
    UFUNCTION(BlueprintPure, Category = "Object") int32 GetTier() const;          // 0 = 장착 불가 시설
    UFUNCTION(BlueprintPure, Category = "Object") bool  IsFixed() const;          // 잡을 수 없음 (거주지)
    UFUNCTION(BlueprintPure, Category = "Object") int32 GetNumSlots() const;
    UFUNCTION(BlueprintPure, Category = "Object") int32 GetSlotTier(int32 Slot) const;
    UFUNCTION(BlueprintPure, Category = "Object") int32 GetNumPorts() const;
    UFUNCTION(BlueprintPure, Category = "Object") bool  CanUsePorts() const;      // 장착된 T1 모듈은 포트 사용 불가
    UFUNCTION(BlueprintPure, Category = "Object") bool  IsAttached() const { return ParentId >= 0; }

    UFUNCTION(BlueprintPure, Category = "Object") FVector GetSlotLocalOffset(int32 Slot) const;
    UFUNCTION(BlueprintPure, Category = "Object") FVector GetSlotWorldLocation(int32 Slot) const;

    // 모듈(ModuleTier)이 Slot번 칸부터 들어갈 수 있는 칸 모양인지 / 놓일 위치 (중형 모듈은 2칸 가운데)
    UFUNCTION(BlueprintPure, Category = "Object") bool    CanModuleFitAt(int32 Slot, int32 ModuleTier) const;
    UFUNCTION(BlueprintPure, Category = "Object") FVector GetModuleSlotLocalOffset(int32 Slot, int32 ModuleTier) const;
    UFUNCTION(BlueprintPure, Category = "Object") FVector GetModuleSlotWorldLocation(int32 Slot, int32 ModuleTier) const;
    UFUNCTION(BlueprintPure, Category = "Object") FVector GetPortLocalOffset(int32 Port) const;
    UFUNCTION(BlueprintPure, Category = "Object") FVector GetPortWorldLocation(int32 Port) const;

    // 진행률 0~1. 패킷 사이는 속도로 직접 채운다
    UFUNCTION(BlueprintPure, Category = "Process") float GetProgressRatio() const;
    UFUNCTION(BlueprintPure, Category = "Process") float GetRemainSeconds() const;

    // ---------- 블루프린트 연출용 이벤트 ----------
    UFUNCTION(BlueprintImplementableEvent, Category = "Object")  void OnAttachChanged(bool bAttached);   // 장착되면 받침대 숨기기 등
    UFUNCTION(BlueprintImplementableEvent, Category = "Object")  void OnHoldChanged(int32 NewHolderId);
    UFUNCTION(BlueprintImplementableEvent, Category = "Power")   void OnPowerChanged(int32 State, float Ratio);
    UFUNCTION(BlueprintImplementableEvent, Category = "Process") void OnProcessChanged(int32 State);
    UFUNCTION(BlueprintImplementableEvent, Category = "Slots")   void OnSlotsChanged();

    // ---------- 전선 (그리기는 블루프린트) ----------
    // 연결 확정. bIsSource = 이 포트에서 전선을 꺼낸 쪽 (이쪽이 전선을 그리면 된다)
    UFUNCTION(BlueprintImplementableEvent, Category = "Cable")
    void OnCableConnected(int32 Port, APlacedObject* Other, int32 OtherPort, bool bIsSource);

    // 연결 끊김 (뽑기, 5m 초과, 시설 삭제 등)
    UFUNCTION(BlueprintImplementableEvent, Category = "Cable")
    void OnCableDisconnected(int32 Port);

    // 누군가 이 포트의 전선을 잡음 (CableHolderId = -1 이면 놓음 -> 전선을 구멍으로 되감기)
    UFUNCTION(BlueprintImplementableEvent, Category = "Cable")
    void OnCableHeld(int32 Port, int32 CableHolderId);

    // 끄는 중인 전선 끝의 월드 위치 (나와 다른 사람 모두, 끄는 동안 계속 옴)
    UFUNCTION(BlueprintImplementableEvent, Category = "Cable")
    void OnCableDragged(int32 Port, FVector EndWorld);

    // 진행 속도 (U/s). 발전기는 전력 비율과 무관
    float GetProcessRate() const;

    // 사양표의 넣는 칸·완성 칸 수만큼 빈 칸을 만든다
    void InitSlotsFromSpec();

    UFUNCTION(BlueprintPure, Category = "Slots") int32 GetNumInSlots() const;
    UFUNCTION(BlueprintPure, Category = "Slots") int32 GetNumOutSlots() const;

    // 에디터·플레이 확인용: 슬롯(초록)·포트(노랑) 위치를 그린다. 사양표 위치를 맞출 때 켠다
    UPROPERTY(EditAnywhere, Category = "Object|Debug")
    bool bDrawSlotsAndPorts = false;

protected:
    virtual void BeginPlay() override;
    virtual void Tick(float DeltaSeconds) override;
};
