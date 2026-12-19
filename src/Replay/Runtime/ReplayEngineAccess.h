#pragma once

#include <cstring>
#include <string>

#include "SDK.hpp"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayEngine {
    // Validate retained UObjects against GObjects before dereferencing them.
    bool IsLiveObject(UObject* object);

    // A live object is allocated for its whole class, so once GObjects vouches
    // for it and its class chain reaches expectedClass, its fields up to
    // sizeof(T) are readable without querying the memory.
    template<typename T>
    bool IsLiveInstance(T* object, UClass* expectedClass) {
        if (!object || !expectedClass || !IsLiveObject(object) || !IsLiveObject(expectedClass)) return false;

        UClass* objectClass = object->Class;
        for (int depth = 0; objectClass && depth < 128; ++depth) {
            if (!IsLiveObject(objectClass)) return false;
            if (objectClass == expectedClass) return true;
            objectClass = static_cast<UClass*>(objectClass->SuperField);
        }
        return false;
    }

    template<typename T>
    bool IsLive(T* object) {
        return IsLiveInstance(object, T::StaticClass());
    }

    template<typename T>
    struct ArrayView {
        T* data = nullptr;
        int count = 0;
        int capacity = 0;
    };

    template<typename T>
    bool SnapshotArray(const TArray<T>& source, ArrayView<T>* destination, const int maximumCount) {
        static_assert(sizeof(ArrayView<T>) == sizeof(TArray<T>));
        if (!destination || !ReplayMemory::IsReadable(&source, sizeof(source))) return false;

        std::memcpy(destination, &source, sizeof(*destination));
        if (destination->count < 0 || destination->capacity < destination->count || destination->count > maximumCount) {
            return false;
        }
        if (destination->count == 0) return true;
        return destination->data && ReplayMemory::IsReadable(destination->data, static_cast<std::size_t>(destination->count) * sizeof(T));
    }

    template<typename Key, typename Value>
    struct MapView {
        using MapType = TMap<Key, Value>;
        using ElementType = typename MapType::ElementType;
        using PairType = typename MapType::PairType;

        const ElementType* elements = nullptr;
        const std::uint32_t* allocationFlags = nullptr;
        int maximumIndex = 0;
        int count = 0;

        bool IsAllocated(const int index) const {
            if (index < 0 || index >= maximumIndex || !allocationFlags) return false;
            const auto unsignedIndex = static_cast<std::uint32_t>(index);
            return (allocationFlags[unsignedIndex >> 5u] & (1u << (unsignedIndex & 31u))) != 0;
        }

        const PairType* GetByIndex(const int index) const {
            return IsAllocated(index) ? &elements[index].Pair : nullptr;
        }
    };

    template<typename Key, typename Value>
    bool SnapshotMap(const TMap<Key, Value>& source, MapView<Key, Value>* destination, const int maximumCount) {
        if (!destination || maximumCount < 0 || !ReplayMemory::IsReadable(&source, sizeof(source))) return false;

        const int maximumIndex = source.GetMaxIndex();
        const int capacity = source.GetCapacity();
        const int freeCount = source.GetFreeCount();
        const int allocationBits = source.GetAllocationBitCount();
        const int allocationCapacity = source.GetAllocationBitCapacity();
        if (maximumIndex < 0 || maximumIndex > maximumCount || capacity < maximumIndex || capacity > maximumCount || freeCount < 0 || freeCount > maximumIndex || allocationBits < maximumIndex || allocationCapacity < allocationBits) {
            return false;
        }

        destination->elements = source.GetElements();
        destination->allocationFlags = source.GetAllocationData();
        destination->maximumIndex = maximumIndex;
        destination->count = maximumIndex - freeCount;
        if (maximumIndex == 0) return true;

        const std::size_t elementBytes = static_cast<std::size_t>(maximumIndex) * sizeof(typename TMap<Key, Value>::ElementType);
        const std::size_t allocationWords = (static_cast<std::size_t>(maximumIndex) + 31u) / 32u;
        return destination->elements && ReplayMemory::IsReadable(destination->elements, elementBytes) && destination->allocationFlags && ReplayMemory::IsReadable(destination->allocationFlags, allocationWords * sizeof(std::uint32_t));
    }

    struct ObjectContext {
        UEngine* engine = nullptr;
        APlayerController* controller = nullptr;
        AWorldInfo* world = nullptr;
    };

    ObjectContext ResolveObjectContext();
    ObjectContext ResolveGameThreadContext();

    ATgDemoRecSpectator* AsDemoController(APlayerController* controller);

    std::string ChampionNameFromPawn(APawn* pawn);

    std::string LocalChampionName(APlayerController* controller);

    std::string LocalPlayerName(UEngine* engine);

    bool IsLiveMatch(APlayerController* controller, AWorldInfo* world);

    struct ConsoleResult {
        bool executed = false;
        std::string output;
    };

    ConsoleResult RunConsoleCommand(APlayerController* controller, const std::wstring& command);
} // namespace ReplayEngine
