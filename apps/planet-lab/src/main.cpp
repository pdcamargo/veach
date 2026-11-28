// veach-planet-lab: one generated planet, its biomes and terrain features, edited live (docs/specs/biomes/spec.md,
// VCH-158). Humans fly the camera with keys; agents set the same components and call the planet_* MCP tools.
//   veach-planet-lab --window
//   veach-planet-lab --script scripts/planet_lab.luau --rhi metal --headless --frames 600 --screenshot out.png
//   veach-planet-lab --mcp --headless --rhi metal

#include "planet_lab.hpp"

#include <veach/veach.hpp>

int main(int argc, char** argv) {
    veach::Engine engine({.name = "veach-planet-lab", .default_project = VEACH_PLANET_LAB_PROJECT_DIR}, argc, argv);
    planet_lab::import_modules(engine);
    return engine.run();
}
