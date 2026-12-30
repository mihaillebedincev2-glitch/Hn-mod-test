// Minimal stub of Unreal/AActor.hpp.
#pragma once
#include <Unreal/UObject.hpp>

namespace RC::Unreal
{
    class FVector
    {
      public:
        FVector() = default;
        float X() const { return x; }
        float Y() const { return y; }
        float Z() const { return z; }
        void SetX(float v) { x = v; }
        void SetY(float v) { y = v; }
        void SetZ(float v) { z = v; }

      private:
        float x{};
        float y{};
        float z{};
    };

    class AActor : public UObject
    {
    };
} // namespace RC::Unreal
