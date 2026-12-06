#pragma once

#include "kaput/geometry/MeshData.h"

#include <array>
#include <string_view>

namespace kaput::geometry {

// Podstawowe ksztalty ("Part" jak w Roblox Studio). Wszystkie maja rozmiar 1x1x1,
// srodek w (0,0,0); rozmiar obiektu nadaje skala transformacji.
enum class PrimitiveShape : std::uint8_t { Block, Sphere, Cylinder, Wedge, Plane, Count };

inline constexpr std::array<std::string_view, static_cast<std::size_t>(PrimitiveShape::Count)> kPrimitiveNames{
    "Block", "Sphere", "Cylinder", "Wedge", "Plane"};

std::string_view primitiveName(PrimitiveShape shape);
bool primitiveFromName(std::string_view name, PrimitiveShape& out);

MeshData makePrimitive(PrimitiveShape shape);

MeshData makeBlock();
MeshData makeSphere(int slices = 32, int stacks = 16);
MeshData makeCylinder(int slices = 32);
MeshData makeWedge();
MeshData makePlane();

} // namespace kaput::geometry
