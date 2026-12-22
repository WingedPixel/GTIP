#pragma once
#include "../core/types.h"
#include <vector>

namespace gtip {

struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};

class MeshGenerator {
public:
    static std::vector<MeshData> generateAllMeshes();
};

} // namespace gtip
