#include "Craft/PlacedObject.h"

#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "../../../Shared/Protocol.h"

namespace
{
    const ObjectSpec* FindSpec(int32 Type)
    {
        return (Type >= 0 && Type < OBJ_COUNT) ? &OBJECT_SPECS[Type] : nullptr;
    }
}

APlacedObject::APlacedObject()
{
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.bStartWithTickEnabled = false;     // 디버그 그리기를 켰을 때만 Tick

    Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
    RootComponent = Root;
    Root->SetMobility(EComponentMobility::Movable);     // 끌어서 옮기므로
}

void APlacedObject::BeginPlay()
{
    Super::BeginPlay();
    SetActorTickEnabled(bDrawSlotsAndPorts);
}

void APlacedObject::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (!bDrawSlotsAndPorts) return;

    for (int32 i = 0; i < GetNumSlots(); ++i)
        DrawDebugSphere(GetWorld(), GetSlotWorldLocation(i), 25.f, 8, FColor::Green, false, -1.f, 0, 2.f);
    for (int32 i = 0; i < GetNumPorts(); ++i)
        DrawDebugSphere(GetWorld(), GetPortWorldLocation(i), 10.f, 8, FColor::Yellow, false, -1.f, 0, 2.f);
}

int32 APlacedObject::GetTier() const
{
    const ObjectSpec* S = FindSpec(ObjectType);
    return S ? S->tier : 0;
}

bool APlacedObject::IsFixed() const
{
    const ObjectSpec* S = FindSpec(ObjectType);
    return S ? S->fixed != 0 : true;
}

int32 APlacedObject::GetNumSlots() const
{
    const ObjectSpec* S = FindSpec(ObjectType);
    return S ? S->num_slots : 0;
}

int32 APlacedObject::GetSlotTier(int32 Slot) const
{
    const ObjectSpec* S = FindSpec(ObjectType);
    return (S && Slot >= 0 && Slot < S->num_slots) ? S->slots[Slot].tier : 0;
}

int32 APlacedObject::GetNumPorts() const
{
    const ObjectSpec* S = FindSpec(ObjectType);
    return S ? S->num_ports : 0;
}

bool APlacedObject::CanUsePorts() const
{
    const ObjectSpec* S = FindSpec(ObjectType);
    if (!S || S->num_ports == 0) return false;
    return !(S->ports_ground_only && IsAttached());
}

FVector APlacedObject::GetSlotLocalOffset(int32 Slot) const
{
    const ObjectSpec* S = FindSpec(ObjectType);
    if (!S || Slot < 0 || Slot >= S->num_slots) return FVector::ZeroVector;
    return FVector(S->slots[Slot].x, S->slots[Slot].y, S->slots[Slot].z);
}

FVector APlacedObject::GetSlotWorldLocation(int32 Slot) const
{
    return GetActorTransform().TransformPositionNoScale(GetSlotLocalOffset(Slot));
}

bool APlacedObject::CanModuleFitAt(int32 Slot, int32 ModuleTier) const
{
    const ObjectSpec* S = FindSpec(ObjectType);
    return S && slots_fit(*S, Slot, static_cast<unsigned char>(ModuleTier));
}

FVector APlacedObject::GetModuleSlotLocalOffset(int32 Slot, int32 ModuleTier) const
{
    const ObjectSpec* S = FindSpec(ObjectType);
    if (!S || Slot < 0 || Slot >= S->num_slots) return FVector::ZeroVector;
    float X, Y, Z;
    module_slot_local(*S, Slot, static_cast<unsigned char>(ModuleTier), X, Y, Z);
    return FVector(X, Y, Z);
}

FVector APlacedObject::GetModuleSlotWorldLocation(int32 Slot, int32 ModuleTier) const
{
    return GetActorTransform().TransformPositionNoScale(GetModuleSlotLocalOffset(Slot, ModuleTier));
}

FVector APlacedObject::GetPortLocalOffset(int32 Port) const
{
    const ObjectSpec* S = FindSpec(ObjectType);
    if (!S || Port < 0 || Port >= S->num_ports) return FVector::ZeroVector;
    return FVector(S->ports[Port].x, S->ports[Port].y, S->ports[Port].z);
}

FVector APlacedObject::GetPortWorldLocation(int32 Port) const
{
    return GetActorTransform().TransformPositionNoScale(GetPortLocalOffset(Port));
}

void APlacedObject::InitSlotsFromSpec()
{
    InSlots.SetNum(GetNumInSlots());
    OutSlots.SetNum(GetNumOutSlots());
}

int32 APlacedObject::GetNumInSlots() const
{
    const ObjectSpec* S = FindSpec(ObjectType);
    return S ? S->in_slots : 0;
}

int32 APlacedObject::GetNumOutSlots() const
{
    const ObjectSpec* S = FindSpec(ObjectType);
    return S ? S->out_slots : 0;
}

float APlacedObject::GetProcessRate() const
{
    if (ProcessState != PROC_RUNNING) return 0.f;
    const ObjectSpec* S = FindSpec(ObjectType);
    if (!S) return 0.f;

    // 발전기는 쓰는 곳이 없어도 produce 속도로 탄다. 나머지는 consume x 전력 비율
    if (S->produce > 0.f && S->consume <= 0.f) return S->produce;
    return S->consume * PowerRatio;
}

float APlacedObject::GetProgressRatio() const
{
    if (ProcessTotal <= 0.f) return 0.f;
    const UWorld* World = GetWorld();
    const double Now = World ? World->GetTimeSeconds() : ProcessReceivedTime;
    const float Done = ProcessDone + GetProcessRate() * static_cast<float>(Now - ProcessReceivedTime);
    return FMath::Clamp(Done / ProcessTotal, 0.f, 1.f);
}

float APlacedObject::GetRemainSeconds() const
{
    const float Rate = GetProcessRate();
    if (Rate <= 0.f) return -1.f;                       // 멈춤
    return (1.f - GetProgressRatio()) * ProcessTotal / Rate;
}
