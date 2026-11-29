// veach-plant-lab: procedural plants, rocks and ground cover side by side, edited live (VCH-163,
// docs/guides/procedural-nature.md). Humans orbit with keys and the mouse; agents set PlantLab, PlantLabCamera and
// ProceduralModel over MCP or Luau.
//   veach-plant-lab --window
//   veach-plant-lab --rhi metal --headless --frames 40 --screenshot out.png
//   veach-plant-lab --mcp --headless --rhi metal

#include "plant_lab.hpp"

#include <veach/veach.hpp>

int main(int argc, char** argv) {
    veach::Engine engine({.name = "veach-plant-lab", .default_project = VEACH_PLANT_LAB_PROJECT_DIR}, argc, argv);
    plant_lab::import_modules(engine);
    return engine.run();
}
