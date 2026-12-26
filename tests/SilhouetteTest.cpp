#include <graphics/scene/SilhouetteLibrary.hpp>
#include <runner/tests/Suite.hpp>

#include <algorithm>
#include <cmath>

namespace
{
    using graphics::scene::Silhouette;

    /// @param mesh Mesh to cut.
    /// @param corners Picture coordinates of a card's triangle.
    /// @return Picture area of the leaves on it, or a negative value if the cut failed or left the triangle.
    float Measure(Silhouette& mesh, const std::array<Silhouette::Point, 3>& corners)
    {
        const auto* patch = mesh.Cut(corners);
        if (!patch || patch->Indices.empty() || patch != mesh.Cut(corners))
            return -1;
        float sum = 0;
        for (std::size_t i = 0; i < patch->Indices.size(); i += 3)
        {
            std::array<Silhouette::Point, 3> p;
            for (unsigned j = 0; j < 3; ++j)
            {
                const auto& weights = patch->Weights[patch->Indices[i + j]];
                if (std::min({ weights[0], weights[1], 1 - weights[0] - weights[1] }) < -1e-4f)
                    return -1;
                for (unsigned axis = 0; axis < 2; ++axis)
                    p[j][axis] = corners[0][axis] + weights[0] * (corners[1][axis] - corners[0][axis]) + weights[1] * (corners[2][axis] - corners[0][axis]);
            }
            sum += std::abs((p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[1][1] - p[0][1]) * (p[2][0] - p[0][0])) / 2;
        }
        return sum;
    }
}

static int Run()
{
    auto mesh = Silhouette::Load(MESH_DIRECTORY "/TreeHero.bin");
    if (!mesh || mesh->GetIdentity().Width != 256 || mesh->GetIdentity().Height != 256)
        return 1;
    // Two triangles show the whole picture, of which 32% are leaves.
    const float lower = Measure(*mesh, { { { 0, 0 }, { 1, 0 }, { 1, 1 } } }), upper = Measure(*mesh, { { { 0, 0 }, { 1, 1 }, { 0, 1 } } });
    const float whole = lower + upper;
    if (lower < 0 || upper < 0 || std::abs(whole - .32f) > .01f)
        return 2;
    // The game's cards split it in four, in any repeat of the picture.
    float split = 0;
    for (const float x : { -3.f, -2.5f })
    {
        split += Measure(*mesh, { { { x, 4 }, { x, 5 }, { x + .5f, 4 } } });
        split += Measure(*mesh, { { { x, 5 }, { x + .5f, 5 }, { x + .5f, 4 } } });
    }
    if (std::abs(split - whole) > 1e-3f)
        return 3;
    // A triangle over two repeats shows the picture twice.
    const float twice = Measure(*mesh, { { { 0, 0 }, { 2, 0 }, { 2, 1 } } }) + Measure(*mesh, { { { 0, 0 }, { 2, 1 }, { 0, 1 } } });
    if (std::abs(twice - 2 * whole) > 2e-3f)
        return 4;
    if (mesh->Cut({ { { 0, 0 }, { 1, 1 }, { 2, 2 } } }) || mesh->Cut({ { { 0, 0 }, { 9, 0 }, { 0, 9 } } }) || mesh->Cut({ { { NAN, 0 }, { 1, 0 }, { 0, 1 } } }))
        return 5;
    // Another picture of the same size keeps its mask.
    graphics::scene::SilhouetteLibrary library(MESH_DIRECTORY);
    const std::vector<std::byte> other(256 * 256, std::byte(255));
    if (library.Find(other, 256, 256) || library.Find(other, 512, 128) || Silhouette::Load(MESH_DIRECTORY "/missing.bin"))
        return 6;
    return 0;
}

static const runner::tests::Suite Test(BRUNNER_TEST_NAME, Run);
