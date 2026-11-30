// veach-ship-lab: ships from generated parts side by side, edited live (VCH-206, docs/guides/ships.md). Humans orbit
// with keys and the mouse and cycle types, styles, seeds and parts; agents set ShipLab, ShipLabCamera, Ship and
// ShipGenerate over MCP or Luau.
//   veach-ship-lab --window
//   veach-ship-lab --rhi metal --headless --frames 30 --screenshot out.png
//   veach-ship-lab --mcp --headless --rhi metal

#include "ship_lab.hpp"

#include <veach/veach.hpp>

int main(int argc, char** argv) {
    veach::Engine engine({.name = "veach-ship-lab", .default_project = VEACH_SHIP_LAB_PROJECT_DIR}, argc, argv);
    ship_lab::import_modules(engine);
    return engine.run();
}
