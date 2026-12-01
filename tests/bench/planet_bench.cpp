// veach-bench-planet (VCH-160, VCH-161; docs/specs/biomes/spec.md): the slice planet's terrain, built from the biome
// catalog, measured and previewed on the CPU. Run by hand on the release preset:
//
//   build/release/tests/veach-bench-planet stream  [--scale S] [--terrain legacy|biomes] [--caves 0] [--find F]
//                                                  [--specialize 0] [--descent 0]
//   build/release/tests/veach-bench-planet preview [--scale S] (--find FEATURE | --lat D --lon D) [--size-km K]
//                                                  [--res N] [--out PATH] [--heading D]
//
//   build/release/tests/veach-bench-planet chunks  [--scale S] [--find F | --lat D --lon D] [--count N] [--tile T]
//   build/release/tests/veach-bench-planet mouths  [--scale S] (--find F | --lat D --lon D) [--size-km K] [--res N]
//   build/release/tests/veach-bench-planet views   [--scale S] (--find F | --lat D --lon D) [--size-km K] [--sea 0]
//
// All take [--cache DIR] (the erosion cache, ADR 0118) and [--erosion-out PREFIX] (each region generated this run as
// PNGs: input and eroded ground, sediment, drainage, and a profile).
//
// All take [--type PLANET_TYPE] [--disable owner/feature,...] [--biomes DIR] (a folder of biome files layered over the
// built-ins, as a project's biomes/ folder is).
//
// stream: VCH-161's numbers. For each altitude of a governed descent (ADR 0059: |v| = max(100 m/s, h / 5 s)) onto a
// place, the selection around a viewer there (chunks, chunks without triangles, boxes classified) and the chunk jobs
// per second the descent asks for, then chunks/s of the streaming jobs (sample and mesh) on all threads over the
// 100 m selection, as veach-bench-terrain does for SP-09's field. Each chunk samples the program specialized to its box
// (VCH-168) unless --specialize 0; with it on, the 100 m chunks are also sampled without and compared, bit for bit.
//
// chunks: VCH-198's measure. N chunks spread over the 100 m selection sampled one after another on one thread, timed
// in that thread's CPU time (a busy machine changes it far less than wall time), best of five, and the hash of every
// sample they hold: a faster interpreter must leave the hash alone.
//
//   build/release/tests/veach-bench-planet enclosed [--scale S] (--find F | --lat D --lon D)
//   build/release/tests/veach-bench-planet probe    [--scale S] --lat D --lon D   (the ground on a 7x7 grid, 3 m apart)
//
// enclosed: VCH-240's measure. The drawn set around a viewer standing at a place, split into connected surfaces: the
// ground, sealed cavities (closed surfaces facing in: air no path reaches) and floating rock; triangles and chunks.
//
// mouths: where cave passages open at the ground and where chambers are, near a place (for screenshots).
//
// preview: a shaded relief of a square of ground (the canonical heights, sun from the north-west, tinted by height)
// and its profile along the view's east-west line at true scale (no vertical exaggeration), as two PNGs: what a
// feature's shape is, without the renderer.

#include <veach/core/dmath.hpp>
#include <veach/core/jobs.hpp>
#include <veach/procgen/field_graph.hpp>
#include <veach/render/png.hpp>
#include <veach/runtime/terrain_surface.hpp>
#include <veach/space/biomes.hpp>
#include <veach/space/gen/address.hpp>
#include <veach/space/realization.hpp>
#include <veach/space/surface.hpp>
#include <veach/voxel/terrain.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#if defined(__APPLE__)
#include <libproc.h>
#include <unistd.h>
#endif
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace veach;
namespace vs = veach::space;
using math::dvec3;

constexpr double pi = 3.141592653589793238462643383279502884;
constexpr double deg = pi / 180.0;

/// Row-major index of (i, j) in rows of `w`.
std::size_t ix(int i, int j, int w) {
    return static_cast<std::size_t>(j) * static_cast<std::size_t>(w) + static_cast<std::size_t>(i);
}

double now_ms() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

dvec3 direction(double lat_deg, double lon_deg) {
    const double lat = lat_deg * deg, lon = lon_deg * deg;
    return {dmath::cos(lat) * dmath::cos(lon), dmath::sin(lat), -dmath::cos(lat) * dmath::sin(lon)};
}

struct Args {
    std::string mode = "stream";
    double scale = 0.1;
    std::string terrain = "biomes";
    std::string type;
    std::string disable;
    std::string biomes;
    std::string find;
    int caves = -1;  ///< 0: every cave feature off; otherwise as the data says
    double lat = 1000.0, lon = 0.0;
    double size_km = 40.0;
    int res = 768;
    double heading = 0.0;
    std::string out = "planet_preview.png";
    std::string cache;        ///< --cache DIR: the erosion cache (empty: memory only)
    std::string erosion_out;  ///< --erosion-out PREFIX: what each generated region's erosion did, as PNGs
    int index = 0;
    int specialize = 1;  ///< 0: every chunk samples the whole program (VCH-168's before)
    int descent = 1;     ///< 0: only the 100 m selection's chunks/s
    int count = 150;     ///< chunks: how many chunks of the selection
    int tile = -1;       ///< chunks: ProgramDensitySettings::tile (-1: the default)
    int sea = 1;         ///< views: 0 counts ground below sea level as dry (an inland basin the sea does not reach)
};

std::set<std::string, std::less<>> split(const std::string& text) {
    std::set<std::string, std::less<>> out;
    std::stringstream in(text);
    std::string word;
    while (std::getline(in, word, ',')) {
        if (!word.empty()) {
            out.insert(word);
        }
    }
    return out;
}

[[noreturn]] void fail(const std::string& message) {
    std::fprintf(stderr, "veach-bench-planet: %s\n", message.c_str());
    std::exit(1);
}

std::vector<vs::BiomeFile> project_files(const std::string& dir) {
    std::vector<vs::BiomeFile> files;
    if (dir.empty()) {
        return files;
    }
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        const std::string name = entry.path().filename().string();
        if (name.ends_with(".biome.json") || name.ends_with(".planet.json")) {
            std::ifstream in(entry.path(), std::ios::binary);
            std::stringstream text;
            text << in.rdbuf();
            files.push_back({"biomes/" + name, text.str()});
        }
    }
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.path < b.path; });
    return files;
}

struct Planet {
    vs::StarSystem system;
    const vs::RealizedBody* home = nullptr;
    std::shared_ptr<const vs::PlanetTerrain> terrain;  ///< null for the legacy terrain
    std::shared_ptr<const voxel::ProgramDensity> density;
};

/// --erosion-out PREFIX: each generated erosion region as <PREFIX><region id>.png, four panels at most 512 px a side:
/// the input ground and the eroded ground (shaded, tinted by height, the same color scale), the sediment and the
/// drainage. And a profile across the middle row, both grounds at true scale.
void write_erosion(const std::string& prefix, const vs::ErosionRegionInfo& r, std::span<const float> input,
                   std::span<const float> eroded, std::span<const float> sediment, std::span<const float> area) {
    const int n = static_cast<int>(r.nodes);
    const int step = std::max(1, n / 512);
    const int m = n / step;
    const auto [lo_it, hi_it] = std::minmax_element(input.begin(), input.end());
    const double lo =
        std::min(static_cast<double>(*lo_it), static_cast<double>(*std::min_element(eroded.begin(), eroded.end())));
    const double hi =
        std::max(static_cast<double>(*hi_it), static_cast<double>(*std::max_element(eroded.begin(), eroded.end())));
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(4 * m * m * 4));
    const int w = 2 * m;
    const auto put = [&](int panel, int i, int j, double rr, double gg, double bb) {
        const int x = (panel % 2) * m + i;
        const int y = (panel / 2) * m + j;
        const std::size_t k =
            (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
        rgba[k] = static_cast<std::uint8_t>(std::clamp(rr, 0.0, 1.0) * 255.0);
        rgba[k + 1] = static_cast<std::uint8_t>(std::clamp(gg, 0.0, 1.0) * 255.0);
        rgba[k + 2] = static_cast<std::uint8_t>(std::clamp(bb, 0.0, 1.0) * 255.0);
        rgba[k + 3] = 255;
    };
    const dvec3 sun = math::normalize(dvec3(-1.0, 1.0, 1.1));
    const auto shade = [&](std::span<const float> h, int panel) {
        for (int j = 0; j < m; ++j) {
            for (int i = 0; i < m; ++i) {
                const int gi = std::clamp(i * step, 1, n - 2);
                const int gj = std::clamp((m - 1 - j) * step, 1, n - 2);  // north up
                const double dzdx = (h[ix(gi + 1, gj, n)] - h[ix(gi - 1, gj, n)]) / (2.0 * r.cell_m);
                const double dzdy = (h[ix(gi, gj + 1, n)] - h[ix(gi, gj - 1, n)]) / (2.0 * r.cell_m);
                const dvec3 nrm = math::normalize(dvec3(-dzdx, -dzdy, 1.0));
                const double light = std::max(0.0, math::dot(nrm, sun));
                const double t = (h[ix(gi, gj, n)] - lo) / std::max(hi - lo, 1.0);
                put(panel, i, j, (0.35 + 0.65 * t) * (0.25 + 0.75 * light), (0.45 + 0.35 * t) * (0.25 + 0.75 * light),
                    (0.35 + 0.25 * t) * (0.25 + 0.75 * light));
            }
        }
    };
    shade(input, 0);
    shade(eroded, 1);
    const double cell_area = r.cell_m * r.cell_m;
    for (int j = 0; j < m; ++j) {
        for (int i = 0; i < m; ++i) {
            const std::size_t k = ix(i * step, (m - 1 - j) * step, n);
            const double sd = std::min(1.0, sediment[k] / 20.0);
            put(2, i, j, 0.2 + 0.8 * sd, 0.2 + 0.6 * sd, 0.2);
            const double f = std::log2(std::max(1.0, area[k] / cell_area)) / std::log2(static_cast<double>(n) * n);
            put(3, i, j, 0.1, 0.1 + 0.5 * f, 0.15 + 0.85 * f);
        }
    }
    const std::string id = r.name.substr(r.name.find("erosion.") + 8);
    const std::string path = prefix + id + ".png";
    if (auto ok = render::write_png(path, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(w), rgba); !ok) {
        fail(ok.error().message);
    }
    // The profile along the middle row (west to east), at true scale: the input grey, the eroded ground red.
    const int pw = 1600;
    const double span_m = r.size_m;
    const int ph = std::max(64, static_cast<int>((hi - lo) / span_m * pw) + 20);
    std::vector<std::uint8_t> prof(static_cast<std::size_t>(pw * ph * 4), 255);
    for (int x = 0; x < pw; ++x) {
        const int gi = std::min(n - 1, x * n / pw);
        for (int pass = 0; pass < 2; ++pass) {
            const double hv = (pass == 0 ? input : eroded)[ix(gi, n / 2, n)];
            const int y = ph - 10 - static_cast<int>((hv - lo) / span_m * pw);
            for (int yy = std::max(0, y); yy < ph; ++yy) {
                const std::size_t k = (static_cast<std::size_t>(yy) * pw + static_cast<std::size_t>(x)) * 4;
                if (pass == 0) {
                    prof[k] = prof[k + 1] = prof[k + 2] = 190;
                } else if (yy < y + 2) {
                    prof[k] = 200;
                    prof[k + 1] = prof[k + 2] = 30;
                }
            }
        }
    }
    const std::string ppath = prefix + id + "_profile.png";
    if (auto ok = render::write_png(ppath, static_cast<std::uint32_t>(pw), static_cast<std::uint32_t>(ph), prof); !ok) {
        fail(ok.error().message);
    }
    double moved = 0.0;
    for (std::size_t k = 0; k < input.size(); ++k) {
        moved += std::fabs(static_cast<double>(eroded[k]) - input[k]);
    }
    std::printf("%s: input %.0f to %.0f m, eroded %.0f to %.0f m, mean |change| %.1f m; wrote %s\n", r.name.c_str(),
                static_cast<double>(*lo_it), static_cast<double>(*hi_it),
                static_cast<double>(*std::min_element(eroded.begin(), eroded.end())),
                static_cast<double>(*std::max_element(eroded.begin(), eroded.end())),
                moved / static_cast<double>(input.size()), path.c_str());
}

Planet make_planet(const Args& a) {
    const std::uint64_t address = ::space::gen::parse_system_address("S:1000400100008000")->value;
    auto system = vs::realize({.seed = 42, .system = address, .scale = a.scale});
    if (!system) {
        fail(system.error().message);
    }
    Planet p{.system = std::move(*system)};
    p.home = p.system.home();
    if (a.terrain == "legacy") {
        auto d = vs::terrain_density(p.system, *p.home);
        if (!d) {
            fail(d.error().message);
        }
        p.density = *d;
        return p;
    }
    std::vector<vs::BiomeFile> files = project_files(a.biomes);
    auto catalog = vs::build_biome_catalog(files);
    if (!catalog) {
        fail(catalog.error().message + " / " + catalog.error().hint);
    }
    vs::TerrainOptions options{.disabled_features = split(a.disable), .planet_type = a.type};
    static JobSystem erosion_jobs(0);
    options.jobs = &erosion_jobs;
    options.erosion_cache = a.cache;
    if (!a.erosion_out.empty()) {
        options.on_eroded = [prefix = a.erosion_out](const vs::ErosionRegionInfo& r, std::span<const float> input,
                                                     std::span<const float> eroded, std::span<const float> sediment,
                                                     std::span<const float> area) {
            write_erosion(prefix, r, input, eroded, sediment, area);
        };
    }
    if (a.caves == 0) {
        // Every cave feature of the planet's biomes off.
        for (const auto& [id, biome] : catalog->biomes()) {
            for (const vs::FeatureSpec& f : biome.features) {
                if (f.kind.starts_with("space:caves")) {
                    options.disabled_features.insert(id + "/" + f.id);
                }
            }
        }
    }
    auto t = vs::planet_terrain(p.system, *p.home, *catalog, options);
    if (!t) {
        fail(t.error().message + " / " + t.error().hint);
    }
    p.terrain = *t;
    p.density = (*t)->density();
    for (const vs::ErosionRegionInfo& r : p.terrain->erosion_regions()) {
        std::printf("%s: %.4f, %.4f, %.1f km at %.1f m (%u nodes), %s in %.0f ms, %zu bytes, map %016llx\n",
                    r.name.c_str(), r.latitude_deg, r.longitude_deg, r.size_m / 1000.0, r.cell_m, r.nodes,
                    r.source.c_str(), r.milliseconds, r.file_bytes, static_cast<unsigned long long>(r.map_hash));
    }
    return p;
}

/// The same density with ProgramDensitySettings::specialize set.
std::shared_ptr<const voxel::ProgramDensity> with_specialize(const voxel::ProgramDensity& d, bool on) {
    voxel::ProgramDensitySettings settings = d.settings();
    settings.specialize = on;
    auto made = voxel::ProgramDensity::make(d.program(), std::move(settings));
    if (!made) {
        fail(made.error().message);
    }
    return *made;
}

/// Where a feature changes the ground most (planet_find's grid), or the given place.
std::pair<double, double> place_of(const Planet& p, const Args& a) {
    if (a.find.empty()) {
        return {a.lat == 1000.0 ? 20.0 : a.lat, a.lon};
    }
    if (!p.terrain) {
        fail("--find needs the biome terrain");
    }
    struct Hit {
        double score, lat, lon;
    };
    std::vector<Hit> hits;
    for (int i = 0; i < 100; ++i) {
        const double lat = -89.1 + 178.2 * i / 99.0;
        const int columns = std::max(8, static_cast<int>(200.0 * std::cos(lat * deg)));
        for (int j = 0; j < columns; ++j) {
            const double lon = -180.0 + 360.0 * (j + 0.5) / columns;
            const vs::TerrainPoint t = p.terrain->query(direction(lat, lon) * p.home->radius);
            double score = 0.0;
            for (const auto& f : t.features) {
                if (f.feature == a.find) {
                    score = std::fabs(f.meters);
                }
            }
            for (const auto& w : t.biomes) {
                if (w.biome == a.find) {
                    score = w.weight;
                }
            }
            hits.push_back({score, lat, lon});
        }
    }
    std::sort(hits.begin(), hits.end(), [](const Hit& x, const Hit& y) { return x.score > y.score; });
    // Distinct places: skip hits within 3 degrees of a better one.
    std::vector<Hit> places;
    for (const Hit& h : hits) {
        bool near = false;
        for (const Hit& q : places) {
            near = near || (std::fabs(h.lat - q.lat) < 3.0 && std::fabs(h.lon - q.lon) < 3.0);
        }
        if (!near) {
            places.push_back(h);
        }
        if (static_cast<int>(places.size()) > a.index) {
            break;
        }
    }
    if (places.empty() || places.back().score <= 0.0) {
        fail("no place where " + a.find + " shapes the ground");
    }
    std::printf("%s strongest at %.3f, %.3f (%.0f)\n", a.find.c_str(), places.back().lat, places.back().lon,
                places.back().score);
    return {places.back().lat, places.back().lon};
}

/// The generated heights at the directions (m above the radius, without caves): the density program's own output
/// on the sphere of the body's radius.
std::vector<float> heights(const Planet& p, const std::vector<dvec3>& dirs) {
    const procgen::FieldProgram& program = p.density->program();
    std::size_t index = 0;
    for (std::size_t o = 0; o < program.outputs.size(); ++o) {
        if (program.outputs[o].name == p.density->settings().density_output) {
            index = o;
        }
    }
    const procgen::Lattice lattice{.spacing_m = 0.5, .origin_m = {0.0, 0.0, 0.0}};
    std::vector<procgen::LatticePoint> points(dirs.size());
    for (std::size_t i = 0; i < dirs.size(); ++i) {
        const dvec3 q = dirs[i] * p.home->radius;
        points[i] = {static_cast<std::int64_t>(std::floor(q.x / 0.5 + 0.5)),
                     static_cast<std::int64_t>(std::floor(q.y / 0.5 + 0.5)),
                     static_cast<std::int64_t>(std::floor(q.z / 0.5 + 0.5))};
    }
    std::vector<float> values(points.size() * program.outputs.size());
    JobSystem jobs(0);
    const std::size_t n = points.size();
    jobs.parallel_for("preview", n, 4096, [&](std::size_t begin, std::size_t end) {
        std::vector<float> part((end - begin) * program.outputs.size());
        procgen::evaluate(program, lattice, std::span(points).subspan(begin, end - begin), part);
        for (std::size_t o = 0; o < program.outputs.size(); ++o) {
            std::copy_n(part.begin() + static_cast<std::ptrdiff_t>(o * (end - begin)), end - begin,
                        values.begin() + static_cast<std::ptrdiff_t>(o * n + begin));
        }
    });
    std::vector<float> h(n);
    const double s = p.density->settings().density_scale;
    for (std::size_t i = 0; i < n; ++i) {
        h[i] = static_cast<float>(-s * values[index * n + i]);
    }
    return h;
}

void preview(const Args& a) {
    const Planet p = make_planet(a);
    const auto [lat, lon] = place_of(p, a);
    const dvec3 up = direction(lat, lon);
    const dvec3 north0{-dmath::sin(lat * deg) * dmath::cos(lon * deg), dmath::cos(lat * deg),
                       dmath::sin(lat * deg) * dmath::sin(lon * deg)};
    const dvec3 east0 = math::cross(north0, up);
    const double hd = a.heading * deg;
    const dvec3 north = north0 * std::cos(hd) + east0 * std::sin(hd);
    const dvec3 east = math::cross(north, up);
    const int n = a.res;
    const double size = a.size_km * 1000.0;
    const double cell = size / n;
    const double radius = p.home->radius;
    std::vector<dvec3> dirs(ix(0, n, n));
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            const double x = (i + 0.5 - 0.5 * n) * cell;
            const double y = (0.5 * n - j - 0.5) * cell;
            dirs[ix(i, j, n)] = math::normalize(up * radius + east * x + north * y);
        }
    }
    const std::vector<float> h = heights(p, dirs);
    if (p.terrain) {
        // What the surface puts on the middle of the view, flat and on a vertical wall.
        JobSystem lib_jobs(1);
        auto library = load_terrain_library(vs::surface_layers(), {}, lib_jobs);
        auto desc = library ? p.terrain->surface(**library, false)
                            : Result<TerrainSurfaceDesc>(std::unexpected(library.error()));
        if (desc) {
            auto surface = std::make_shared<TerrainSurface>(*library, *desc);
            const dvec3 at = up * (radius + static_cast<double>(h[ix(n / 2, n / 2, n)]));
            const std::array<TerrainVertexInput, 2> v{
                {{.position = at, .normal = math::vec3(up)}, {.position = at, .normal = math::vec3(east)}}};
            std::array<std::array<float, 6>, 2> w{};
            surface->weights(v, w);
            for (int k = 0; k < 2; ++k) {
                std::printf("%s:", k == 0 ? "flat" : "wall");
                for (std::size_t sl = 0; sl < desc->slots.size(); ++sl) {
                    std::printf(" L%u %.2f", desc->slots[sl].layer, w[static_cast<std::size_t>(k)][sl]);
                }
                std::printf("\n");
            }
        }
    }
    const auto [lo_it, hi_it] = std::minmax_element(h.begin(), h.end());
    const double lo = *lo_it, hi = *hi_it;
    std::printf("place %.4f, %.4f: %.1f km square, heights %.0f to %.0f m (relief %.0f m, radius %.0f m)\n", lat, lon,
                a.size_km, lo, hi, p.home->relief, p.home->radius);
    std::vector<std::uint8_t> rgba(ix(0, n, n) * 4);
    const dvec3 sun = math::normalize(dvec3(-1.0, 1.0, 1.1));  // x east, y north, z up
    const auto at = [&](int i, int j) {
        return static_cast<double>(h[ix(std::clamp(i, 0, n - 1), std::clamp(j, 0, n - 1), n)]);
    };
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            const double dx = (at(i + 1, j) - at(i - 1, j)) / (2.0 * cell);
            const double dy = (at(i, j - 1) - at(i, j + 1)) / (2.0 * cell);
            const dvec3 normal = math::normalize(dvec3(-dx, -dy, 1.0));
            const double shade = std::clamp(0.25 + 0.75 * math::dot(normal, sun), 0.0, 1.0);
            const double t = hi > lo ? (at(i, j) - lo) / (hi - lo) : 0.5;
            // Low green-brown to high tan-white.
            const double r = 0.35 + 0.55 * t, g = 0.38 + 0.45 * t, b = 0.28 + 0.5 * t;
            std::uint8_t* px = &rgba[ix(i, j, n) * 4];
            px[0] = static_cast<std::uint8_t>(std::clamp(255.0 * r * shade, 0.0, 255.0));
            px[1] = static_cast<std::uint8_t>(std::clamp(255.0 * g * shade, 0.0, 255.0));
            px[2] = static_cast<std::uint8_t>(std::clamp(255.0 * b * shade, 0.0, 255.0));
            px[3] = 255;
            if (j == n / 2 && (i / 4) % 2 == 0) {
                px[0] = 255, px[1] = 40, px[2] = 40;  // the profile's line
            }
        }
    }
    if (auto ok = render::write_png(a.out, static_cast<std::uint32_t>(n), static_cast<std::uint32_t>(n), rgba); !ok) {
        fail(ok.error().message);
    }
    // The profile along the middle row, at true scale: a strip as wide as the square, as tall as its relief needs.
    const int pw = n;
    const double row_lo = *std::min_element(h.begin() + static_cast<std::ptrdiff_t>(n / 2) * n,
                                            h.begin() + static_cast<std::ptrdiff_t>(n / 2 + 1) * n);
    const double row_hi = *std::max_element(h.begin() + static_cast<std::ptrdiff_t>(n / 2) * n,
                                            h.begin() + static_cast<std::ptrdiff_t>(n / 2 + 1) * n);
    const int ph = std::clamp(static_cast<int>((row_hi - row_lo) / cell) + 40, 60, 4 * n);
    std::vector<std::uint8_t> prof(ix(0, ph, pw) * 4, 255);
    for (int i = 0; i < pw; ++i) {
        const int top = ph - 20 - static_cast<int>((at(i, n / 2) - row_lo) / cell);
        for (int j = std::max(top, 0); j < ph; ++j) {
            std::uint8_t* px = &prof[ix(i, j, pw) * 4];
            px[0] = 150, px[1] = 110, px[2] = 80;
        }
    }
    std::string out = a.out;
    out.insert(out.size() - 4, "_profile");
    if (auto ok = render::write_png(out, static_cast<std::uint32_t>(pw), static_cast<std::uint32_t>(ph), prof); !ok) {
        fail(ok.error().message);
    }
    std::printf("wrote %s and %s (profile %.0f to %.0f m, %.1f m per pixel)\n", a.out.c_str(), out.c_str(), row_lo,
                row_hi, cell);
}

void stream(const Args& a) {
    Planet p = make_planet(a);
    if (a.specialize == 0) {
        p.density = with_specialize(*p.density, false);
    }
    const auto [lat, lon] = place_of(p, a);
    const dvec3 up = direction(lat, lon);
    double lo = p.home->radius - 2.0 * p.home->relief - 1000.0, hi = p.home->radius + 2.0 * p.home->relief + 1000.0;
    for (int i = 0; i < 80; ++i) {
        const double mid = 0.5 * (lo + hi);
        (p.density->distance(up.x * mid, up.y * mid, up.z * mid) < 0.0 ? lo : hi) = mid;
    }
    const double ground = lo;
    const auto bound = procgen::lattice_bounds(p.density->program());
    std::printf(
        "terrain %s at s = %g, %.3f, %.3f: ground %.0f m above the radius, %u noise octaves per sample, "
        "%zu program words, caves %s\n",
        a.terrain.c_str(), a.scale, lat, lon, ground - p.home->radius, p.density->program().noise_octaves,
        p.density->program().words.size(), p.density->settings().cave_output.empty() ? "off" : "on");
    for (std::size_t o = 0; o < bound.size(); ++o) {
        std::printf("  output %s: [%.0f, %.0f] m, error %.3g m, lipschitz %.3g\n",
                    p.density->program().outputs[o].name.c_str(), bound[o].lo, bound[o].hi, bound[o].error,
                    bound[o].lipschitz);
    }

    voxel::TerrainSettings settings;
    settings.octree = voxel::OctreeBounds::around_origin(p.density->max_extent() + 16.0);
    settings.lambda = 4.0;
    settings.budget.jobs_per_frame = 1'000'000;
    settings.asynchronous = false;
    JobSystem jobs(0);

    // The governed descent: 60 Hz steps from 10 km to 10 m, then a 10 s skim at 100 m/s; the chunk jobs launched
    // per simulated second (all of them, budget unlimited: the demand).
    std::printf(
        "\n| Altitude | Chunks | Empty | Classified | Select ms | Jobs launched | Sample ms (CPU) |\n"
        "|---|---|---|---|---|---|---|\n");
    voxel::TerrainBody body(p.density, settings);
    const dvec3 east = math::normalize(math::cross(dvec3(0.0, 1.0, 0.0), up));
    double h = 10'000.0, along = 0.0, t = 0.0, second_jobs = 0.0, peak = 0.0, total_jobs = 0.0;
    double next_report = 10'000.0;
    double sample_ms = 0.0, launched_report = 0.0;
    int frames = 0;
    const double dt = 1.0 / 60.0;
    double skim = 0.0;
    std::vector<double> per_second;
    while (a.descent != 0 && skim < 10.0) {
        const dvec3 dir = math::normalize(up * p.home->radius + east * along);
        const dvec3 viewer = dir * (ground + h);
        const std::array<double, 3> v{viewer.x, viewer.y, viewer.z};
        body.set_viewers(std::span(&v, 1));
        const voxel::StreamStats st = body.update(jobs);
        second_jobs += st.launched;
        total_jobs += st.launched;
        launched_report += st.launched;
        sample_ms += st.sample_ms;
        ++frames;
        if (h <= next_report * 1.0001) {
            std::uint32_t empty = 0;
            for (const voxel::ChunkRef& c : body.drawn()) {
                empty += c->mesh.indices.empty() ? 1 : 0;
            }
            std::printf("| %.0f m | %u | %u | %u | %.1f | %.0f | %.0f |\n", h, st.drawn, empty, st.classified,
                        st.select_ms, launched_report, sample_ms);
            launched_report = 0.0;
            sample_ms = 0.0;
            next_report /= 10.0;
        }
        t += dt;
        if (t >= 1.0) {
            per_second.push_back(second_jobs);
            peak = std::max(peak, second_jobs);
            second_jobs = 0.0;
            t -= 1.0;
        }
        if (h > 10.0) {
            h = std::max(10.0, h - std::max(100.0, h / 5.0) * dt);
        } else {
            along += 100.0 * dt;
            skim += dt;
        }
    }
    double mean = 0.0;
    for (const double s : per_second) {
        mean += s;
    }
    mean /= static_cast<double>(std::max<std::size_t>(per_second.size(), 1));
    std::printf("\ndescent 10 km to 10 m and a 10 s skim: %.0f s, %.0f chunk jobs, %.0f per s mean, %.0f per s peak\n",
                static_cast<double>(frames) * dt, total_jobs, mean, peak);

    // Chunks/s of the streaming jobs over the selection 100 m above the ground.
    voxel::TerrainBody still(p.density, settings);
    const dvec3 viewer = up * (ground + 100.0);
    const std::array<double, 3> v{viewer.x, viewer.y, viewer.z};
    still.set_viewers(std::span(&v, 1));
    const voxel::StreamStats first = still.update(jobs);
    const std::vector<voxel::ChunkRef> drawn(still.drawn().begin(), still.drawn().end());
    std::vector<std::unique_ptr<voxel::IsoMesher>> meshers;
    for (std::uint32_t i = 0; i < jobs.thread_count(); ++i) {
        meshers.push_back(voxel::make_transvoxel_mesher({.encoding = p.density->encoding()}));
    }
    // Sample (each chunk's own program, or the whole program for every chunk) and mesh every chunk on all threads;
    // the two interleaved, best of three each, so a busy machine slows both alike.
    const auto whole = with_specialize(*p.density, false);
    const auto run = [&](const voxel::ProgramDensity& d, double& sample_total) {
        std::vector<double> sms(drawn.size());
        const double t0 = now_ms();
        jobs.parallel_for("bench: chunks", drawn.size(), 1, [&](std::size_t begin, std::size_t end) {
            voxel::IsoMesher& mesher = *meshers[jobs.thread_index()];
            for (std::size_t i = begin; i < end; ++i) {
                const voxel::ChunkNeighbors nb{.finer = drawn[i]->slot.finer};
                const double s0 = now_ms();
                voxel::ChunkSamples s;
                d.sample(drawn[i]->slot.key, mesher.face_samples_needed(nb), s);
                sms[i] = now_ms() - s0;
                voxel::ChunkMesh m;
                if (s.has_surface) {
                    mesher.mesh(s, nb, m);
                }
            }
        });
        sample_total = 0.0;
        for (const double x : sms) {
            sample_total += x;
        }
        return now_ms() - t0;
    };
    const bool both = a.specialize != 0;
    double best = 1e30, best_sample = 0.0, best_whole = 1e30, best_whole_sample = 0.0;
    for (int rep = 0; rep < 3; ++rep) {
        double st = 0.0;
        if (both) {
            const double ms = run(*p.density, st);
            if (ms < best) {
                best = ms;
                best_sample = st;
            }
        }
        const double ms = run(*whole, st);
        if (ms < best_whole) {
            best_whole = ms;
            best_whole_sample = st;
        }
    }
    const auto n = static_cast<double>(drawn.size());
    std::printf("100 m: %zu chunks (%u boxes classified) on %u threads\n", drawn.size(), first.classified,
                jobs.thread_count());
    std::printf("  whole program: %.0f chunks/s, %.2f ms sampling per chunk\n", n / (best_whole / 1000.0),
                best_whole_sample / n);
    if (both) {
        std::printf("  specialized (VCH-168): %.0f chunks/s, %.2f ms sampling per chunk\n", n / (best / 1000.0),
                    best_sample / n);
        // The specialized samples against the whole program's, every chunk of the selection, all faces.
        std::vector<std::uint8_t> differs(drawn.size(), 0);
        std::vector<std::uint64_t> hashes(drawn.size(), 0);
        jobs.parallel_for("bench: compare", drawn.size(), 1, [&](std::size_t begin, std::size_t end) {
            for (std::size_t c = begin; c < end; ++c) {
                voxel::ChunkSamples x, y;
                p.density->sample(drawn[c]->slot.key, 0x3F, x);
                whole->sample(drawn[c]->slot.key, 0x3F, y);
                bool same = x.grid.size() == y.grid.size() && x.has_surface == y.has_surface;
                for (std::size_t i = 0; same && i < x.grid.size(); ++i) {
                    same = x.grid[i].distance == y.grid[i].distance && x.grid[i].material == y.grid[i].material;
                }
                for (std::size_t f = 0; same && f < 6; ++f) {
                    same = x.faces[f].size() == y.faces[f].size();
                    for (std::size_t i = 0; same && i < x.faces[f].size(); ++i) {
                        same = x.faces[f][i].distance == y.faces[f][i].distance &&
                               x.faces[f][i].material == y.faces[f][i].material;
                    }
                }
                differs[c] = same ? 0 : 1;
                // Every sample, the faces too: a change to the interpreter must leave this hash alone.
                std::uint64_t sh = voxel::samples_hash(x);
                for (std::size_t f = 0; f < 6; ++f) {
                    for (const voxel::Sample& v : x.faces[f]) {
                        sh = hash(sh, static_cast<std::uint64_t>(static_cast<std::uint16_t>(v.distance)), v.material);
                    }
                }
                hashes[c] = sh;
            }
        });
        std::uint64_t all = hash_id("bench:samples");
        for (const std::uint64_t chunk : hashes) {
            all = hash(all, chunk);
        }
        std::printf("samples hash (the selection's chunks, grids and faces): %016llx\n",
                    static_cast<unsigned long long>(all));
        std::size_t differ = 0;
        for (const std::uint8_t d : differs) {
            differ += d;
        }
        std::printf("specialized samples: %zu of %zu chunks differ from the whole program's\n", differ, drawn.size());
        // What the chunks' specialized programs evaluate, and what specializing costs.
        double octaves = 0.0, words = 0.0, spec_ms = 0.0, local_ms = 0.0, whole_ms = 0.0;
        const procgen::Lattice lod0{.spacing_m = voxel::lod0_cell_meters, .origin_m = {0.0, 0.0, 0.0}};
        for (const voxel::ChunkRef& c : drawn) {
            const auto o = voxel::chunk_origin(c->slot.key);
            const std::int64_t s = voxel::cell_units(c->slot.key.level);
            const std::int64_t half = voxel::chunk_cells / 2;
            const double t0 = now_ms();
            const procgen::FieldProgram local =
                procgen::specialize(p.density->program(), lod0, {o[0] + half * s, o[1] + half * s, o[2] + half * s},
                                    std::sqrt(3.0) * static_cast<double>((half + 2) * s) * voxel::lod0_cell_meters);
            spec_ms += now_ms() - t0;
            octaves += local.noise_octaves;
            words += static_cast<double>(local.words.size());
            // One thread, the chunk's grid evaluated by each program in turn: a busy machine slows both alike.
            const procgen::LatticeBox grid{
                .first = {o[0] - s, o[1] - s, o[2] - s},
                .step = s,
                .count = {voxel::ChunkSamples::grid_n, voxel::ChunkSamples::grid_n, voxel::ChunkSamples::grid_n}};
            thread_local std::vector<float> values;
            values.resize(grid.size() * local.outputs.size());
            const double t1 = now_ms();
            procgen::evaluate(local, lod0, grid, values);
            const double t2 = now_ms();
            procgen::evaluate(p.density->program(), lod0, grid, values);
            local_ms += t2 - t1;
            whole_ms += now_ms() - t2;
        }
        std::printf(
            "specialized programs: %.1f noise octaves and %.0f words per sample on average (whole: %u, %zu), "
            "%.3f ms to specialize a chunk\n",
            octaves / n, words / n, p.density->program().noise_octaves, p.density->program().words.size(), spec_ms / n);
        std::printf("one thread, a chunk's grid in turn: %.2f ms specialized, %.2f ms whole (%.2f times faster)\n",
                    local_ms / n, whole_ms / n, whole_ms / local_ms);
    }
}

/// Cave mouths and chambers near a place: on a grid of columns, where the ground opens into a passage within a few
/// meters of the surface (a mouth), and where a column crosses a room taller than 10 m underground (a chamber).
/// Camera places over a landform for the planet lab (PlanetCamera: latitude, longitude, altitude above the ground,
/// heading, pitch), from the ground's heights on a grid around the place: `inside`, over the lowest ground looking
/// along the lowest way out; `rim`, on the highest ground within 1.5 km of it looking at it; `air`, 3 km up and 7 km
/// away looking down at it.
/// The process's instructions retired so far (macOS; 0 elsewhere): steadier than time on a busy machine.
std::uint64_t instructions() {
#if defined(__APPLE__)
    rusage_info_v4 info{};
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V4, reinterpret_cast<rusage_info_t*>(&info)) == 0) {
        return info.ri_instructions;
    }
#endif
    return 0;
}

/// This thread's CPU time, ms (POSIX); elsewhere the process's CPU time (std::clock): the bench runs one thread.
double thread_ms() {
#if defined(CLOCK_THREAD_CPUTIME_ID)
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return static_cast<double>(t.tv_sec) * 1000.0 + static_cast<double>(t.tv_nsec) / 1.0e6;
#else
    return static_cast<double>(std::clock()) * 1000.0 / static_cast<double>(CLOCKS_PER_SEC);
#endif
}

void chunks(const Args& a) {
    Planet p = make_planet(a);
    if (a.tile >= 0) {
        voxel::ProgramDensitySettings settings = p.density->settings();
        settings.tile = static_cast<std::uint32_t>(a.tile);
        auto made = voxel::ProgramDensity::make(p.density->program(), std::move(settings));
        if (!made) {
            fail(made.error().message);
        }
        p.density = *made;
    }
    const auto [lat, lon] = place_of(p, a);
    const dvec3 up = direction(lat, lon);
    double lo = p.home->radius - 2.0 * p.home->relief - 1000.0, hi = p.home->radius + 2.0 * p.home->relief + 1000.0;
    for (int i = 0; i < 80; ++i) {
        const double mid = 0.5 * (lo + hi);
        (p.density->distance(up.x * mid, up.y * mid, up.z * mid) < 0.0 ? lo : hi) = mid;
    }
    voxel::TerrainSettings settings;
    settings.octree = voxel::OctreeBounds::around_origin(p.density->max_extent() + 16.0);
    settings.lambda = 4.0;
    settings.budget.jobs_per_frame = 1'000'000;
    settings.asynchronous = false;
    JobSystem jobs(0);
    voxel::TerrainBody still(p.density, settings);
    const dvec3 viewer = up * (lo + 100.0);
    const std::array<double, 3> v{viewer.x, viewer.y, viewer.z};
    still.set_viewers(std::span(&v, 1));
    (void)still.update(jobs);
    // Every chunk of the selection with the faces its mesher asks for, a spread of `count` of them timed.
    const auto drawn = still.drawn();
    auto mesher = voxel::make_transvoxel_mesher({.encoding = p.density->encoding()});
    std::vector<std::pair<voxel::ChunkKey, std::uint8_t>> keys;
    const std::size_t want = std::min<std::size_t>(static_cast<std::size_t>(std::max(a.count, 1)), drawn.size());
    for (std::size_t i = 0; i < want; ++i) {
        const voxel::ChunkSlot& slot = drawn[i * drawn.size() / want]->slot;
        keys.emplace_back(slot.key, mesher->face_samples_needed(voxel::ChunkNeighbors{.finer = slot.finer}));
    }
    std::map<std::uint32_t, std::pair<std::uint32_t, double>> levels;  // level: chunks, best ms
    double best = 1e30;
    std::uint64_t all = 0;
    std::uint64_t fewest = ~std::uint64_t{0};
    for (int rep = 0; rep < 5; ++rep) {
        all = hash_id("bench:samples");
        std::map<std::uint32_t, double> ms;
        const std::uint64_t i0 = instructions();
        const double t0 = thread_ms();
        for (const auto& [k, faces] : keys) {
            const double c0 = thread_ms();
            voxel::ChunkSamples s;
            p.density->sample(k, faces, s);
            ms[k.level] += thread_ms() - c0;
            std::uint64_t sh = voxel::samples_hash(s);
            for (std::size_t f = 0; f < 6; ++f) {
                for (const voxel::Sample& x : s.faces[f]) {
                    sh = hash(sh, static_cast<std::uint64_t>(static_cast<std::uint16_t>(x.distance)), x.material);
                }
            }
            all = hash(all, sh);
        }
        const double total = thread_ms() - t0;
        fewest = std::min(fewest, instructions() - i0);
        if (total < best) {
            best = total;
            for (const auto& [l, m] : ms) {
                levels[l].second = m;
            }
        }
    }
    for (const auto& [k, faces] : keys) {
        ++levels[k.level].first;
    }
    std::printf("%zu of the %zu chunks 100 m over %.3f, %.3f\n| Level | Chunks | ms per chunk |\n|---|---|---|\n",
                keys.size(), drawn.size(), lat, lon);
    for (const auto& [l, e] : levels) {
        std::printf("| %u | %u | %.2f |\n", l, e.first, e.second / static_cast<double>(e.first));
    }
    std::printf("%.2f ms of one thread's CPU and %.1f M instructions per chunk (best of 5), samples hash %016llx\n",
                best / static_cast<double>(keys.size()),
                static_cast<double>(fewest) / 1.0e6 / static_cast<double>(keys.size()),
                static_cast<unsigned long long>(all));
}

void views(const Args& a) {
    const Planet p = make_planet(a);
    const auto [lat0, lon0] = place_of(p, a);
    const double radius = p.home->radius;
    const double size = a.size_km * 1000.0;
    const int n = 160;
    const double step = size / n;
    const dvec3 up = direction(lat0, lon0);
    const dvec3 north{-dmath::sin(lat0 * deg) * dmath::cos(lon0 * deg), dmath::cos(lat0 * deg),
                      dmath::sin(lat0 * deg) * dmath::sin(lon0 * deg)};
    const dvec3 east = math::cross(north, up);
    const auto dir_at = [&](double x, double y) {
        return math::normalize(up * radius + east * x + north * y);
    };
    std::vector<dvec3> dirs;
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            dirs.push_back(dir_at((i + 0.5 - 0.5 * n) * step, (j + 0.5 - 0.5 * n) * step));
        }
    }
    const std::vector<float> h = heights(p, dirs);
    const std::optional<double> sea = p.terrain && a.sea != 0 ? p.terrain->sea_level_m() : std::optional<double>{};
    // The lowest dry ground in the middle half of the square.
    int best = -1;
    for (int j = n / 4; j < 3 * n / 4; ++j) {
        for (int i = n / 4; i < 3 * n / 4; ++i) {
            const int k = j * n + i;
            if ((!sea || h[static_cast<std::size_t>(k)] > *sea + 5.0) &&
                (best < 0 || h[static_cast<std::size_t>(k)] < h[static_cast<std::size_t>(best)])) {
                best = k;
            }
        }
    }
    if (best < 0) {
        fail("no dry ground near the place");
    }
    const double bx = (best % n + 0.5 - 0.5 * n) * step, by = (best / n + 0.5 - 0.5 * n) * step;
    const auto latlon = [&](double x, double y) {
        const dvec3 d = dir_at(x, y);
        return std::pair{dmath::asin(d.y) / deg, dmath::atan2(-d.z, d.x) / deg};
    };
    const auto heading = [](double dx, double dy) {
        return std::fmod(std::atan2(dx, dy) / deg + 360.0, 360.0);
    };
    // Along the lowest way out: the direction, of 16, whose ground 1 km out is lowest.
    double low = 1e30, out_dx = 0.0, out_dy = 1.0;
    for (int k = 0; k < 16; ++k) {
        const double t = k * 2.0 * pi / 16.0;
        const int i = static_cast<int>((bx + 1000.0 * std::sin(t)) / step + 0.5 * n);
        const int j = static_cast<int>((by + 1000.0 * std::cos(t)) / step + 0.5 * n);
        if (i >= 0 && j >= 0 && i < n && j < n && h[static_cast<std::size_t>(j * n + i)] < low) {
            low = h[static_cast<std::size_t>(j * n + i)];
            out_dx = std::sin(t);
            out_dy = std::cos(t);
        }
    }
    // The highest ground within 1.5 km.
    int rim = best;
    const int reach = static_cast<int>(1500.0 / step);
    for (int j = std::max(0, best / n - reach); j < std::min(n, best / n + reach + 1); ++j) {
        for (int i = std::max(0, best % n - reach); i < std::min(n, best % n + reach + 1); ++i) {
            const double dx = (i - best % n) * step, dy = (j - best / n) * step;
            if (dx * dx + dy * dy <= 1500.0 * 1500.0 &&
                h[static_cast<std::size_t>(j * n + i)] > h[static_cast<std::size_t>(rim)]) {
                rim = j * n + i;
            }
        }
    }
    const double rx = (rim % n + 0.5 - 0.5 * n) * step, ry = (rim / n + 0.5 - 0.5 * n) * step;
    const auto [ilat, ilon] = latlon(bx, by);
    const auto [rlat, rlon] = latlon(rx, ry);
    const double depth = h[static_cast<std::size_t>(rim)] - h[static_cast<std::size_t>(best)];
    const double rim_dist = std::hypot(bx - rx, by - ry);
    std::printf("inside %.5f %.5f 60 %.0f 2   (ground %.0f m)\n", ilat, ilon, heading(out_dx, out_dy),
                static_cast<double>(h[static_cast<std::size_t>(best)]));
    std::printf("rim %.5f %.5f 150 %.0f %.0f   (ground %.0f m, %.0f m above the floor %.0f m away)\n", rlat, rlon,
                heading(bx - rx, by - ry), -std::atan2(depth + 150.0, std::max(rim_dist, 1.0)) / deg * 0.6,
                static_cast<double>(h[static_cast<std::size_t>(rim)]), depth, rim_dist);
    const double ax = bx - 7000.0 * out_dy, ay = by + 7000.0 * out_dx;  // beside the way out, looking across it
    const auto [alat, alon] = latlon(ax, ay);
    std::printf("air %.5f %.5f 3000 %.0f -22\n", alat, alon, heading(bx - ax, by - ay));
}

void mouths(const Args& a) {
    const Planet p = make_planet(a);
    if (!p.terrain) {
        fail("mouths needs the biome terrain");
    }
    const auto [lat, lon] = place_of(p, a);
    const dvec3 up = direction(lat, lon);
    const dvec3 east = math::normalize(math::cross(dvec3(0.0, 1.0, 0.0), up));
    const dvec3 north = math::cross(up, east);
    const double radius = p.home->radius;
    const int n = std::max(a.res / 4, 8);
    const double cell = a.size_km * 1000.0 / n;
    const voxel::ProgramDensity& d = *p.density;
    int found_mouths = 0, found_rooms = 0;
    for (int j = 0; j < n && (found_mouths < 8 || found_rooms < 8); ++j) {
        for (int i = 0; i < n; ++i) {
            const dvec3 dir = math::normalize(up * radius + east * ((i + 0.5 - 0.5 * n) * cell) +
                                              north * ((0.5 * n - j - 0.5) * cell));
            double ground = radius;
            for (int k = 0; k < 4; ++k) {
                ground = radius + p.terrain->query(dir * ground).height_m;
            }
            const auto air = [&](double depth) {
                const dvec3 q = dir * (ground - depth);
                return d.distance(q.x, q.y, q.z) > 0.0;
            };
            const double la = std::asin(dir.y) / deg, lo = std::atan2(-dir.z, dir.x) / deg;
            if (found_mouths < 8 && air(1.5) && air(3.0)) {
                std::printf("mouth   %.5f, %.5f  ground %.0f m\n", la, lo, ground - radius);
                ++found_mouths;
            }
            if (found_rooms < 8) {
                int run = 0;
                for (double depth = 15.0; depth < 200.0; depth += 1.0) {
                    run = air(depth) ? run + 1 : 0;
                    if (run >= 11) {
                        std::printf("chamber %.5f, %.5f  ground %.0f m, ceiling %.0f m down\n", la, lo, ground - radius,
                                    depth - 11.0);
                        ++found_rooms;
                        break;
                    }
                }
            }
        }
    }
    std::printf("%d mouths, %d chambers in %d columns\n", found_mouths, found_rooms, n * n);
}

/// enclosed (VCH-240): the drawn set around a viewer standing at a place, its triangles split into connected surfaces
/// (welded by lattice position across chunks). The one with the most triangles is the ground; a closed surface whose
/// normals face in is a sealed cavity (air no path reaches), one whose normals face out a floating rock.
void enclosed(const Args& a) {
    Planet p = make_planet(a);
    const auto [lat, lon] = place_of(p, a);
    const dvec3 up = direction(lat, lon);
    double lo = p.home->radius - 2.0 * p.home->relief - 1000.0, hi = p.home->radius + 2.0 * p.home->relief + 1000.0;
    for (int i = 0; i < 80; ++i) {
        const double mid = 0.5 * (lo + hi);
        (p.density->distance(up.x * mid, up.y * mid, up.z * mid) < 0.0 ? lo : hi) = mid;
    }
    const dvec3 viewer = up * (lo + 2.0);
    const auto bound = procgen::lattice_bounds(p.density->program());
    for (std::size_t o = 0; o < bound.size(); ++o) {
        std::printf("output %s: [%.0f, %.0f] m, error %.3g m; ", p.density->program().outputs[o].name.c_str(),
                    bound[o].lo, bound[o].hi, bound[o].error);
    }
    std::printf("max extent %.0f m over the radius\n", p.density->max_extent() - p.home->radius);
    voxel::TerrainSettings settings;
    settings.octree = voxel::OctreeBounds::around_origin(p.density->max_extent() + 16.0);
    settings.lambda = 4.0;
    settings.budget.jobs_per_frame = 1'000'000;
    settings.asynchronous = false;
    JobSystem jobs(0);
    voxel::TerrainBody body(p.density, settings);
    const std::array<double, 3> v{viewer.x, viewer.y, viewer.z};
    body.set_viewers(std::span(&v, 1));
    const double t0 = now_ms();
    double sample_ms = 0.0;
    std::uint32_t launched = 0;
    for (int i = 0; i < 64; ++i) {
        const voxel::StreamStats st = body.update(jobs);
        sample_ms += st.sample_ms;
        launched += st.launched;
        if (st.launched == 0 && i > 2) {
            break;
        }
    }
    const double stream_ms = now_ms() - t0;

    // Union-find over welded vertices.
    struct Key {
        std::array<std::int64_t, 3> f;
        bool operator==(const Key&) const = default;
    };
    struct KeyHash {
        std::size_t operator()(const Key& k) const {
            std::uint64_t h = 1469598103934665603ull;
            for (const std::int64_t x : k.f) {
                h = (h ^ static_cast<std::uint64_t>(x)) * 1099511628211ull;
                h ^= h >> 29;
            }
            return static_cast<std::size_t>(h);
        }
    };
    std::unordered_map<Key, std::uint32_t, KeyHash> ids;
    std::vector<std::uint32_t> parent;
    const auto find = [&](std::uint32_t x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };
    struct Tri {
        std::uint32_t v[3];
        std::uint32_t chunk;
    };
    std::vector<Tri> tris;
    std::vector<dvec3> pos, nrm;
    const std::span<const voxel::ChunkRef> drawn = body.drawn();
    for (std::uint32_t c = 0; c < drawn.size(); ++c) {
        const voxel::ChunkMesh& m = drawn[c]->mesh;
        std::vector<std::uint32_t> local(m.fixed.size());
        for (std::size_t i = 0; i < m.fixed.size(); ++i) {
            auto [it, fresh] = ids.try_emplace(Key{m.fixed[i]}, static_cast<std::uint32_t>(parent.size()));
            if (fresh) {
                parent.push_back(it->second);
                pos.push_back(dvec3(static_cast<double>(m.fixed[i][0]), static_cast<double>(m.fixed[i][1]),
                                    static_cast<double>(m.fixed[i][2])) *
                                  (voxel::lod0_cell_meters / static_cast<double>(voxel::fixed_one)) -
                              viewer);
                nrm.push_back(dvec3(m.normal[i][0], m.normal[i][1], m.normal[i][2]));
            }
            local[i] = it->second;
        }
        for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
            Tri tri{{local[m.indices[t]], local[m.indices[t + 1]], local[m.indices[t + 2]]}, c};
            tris.push_back(tri);
            for (int k = 1; k < 3; ++k) {
                const std::uint32_t ra = find(tri.v[0]), rb = find(tri.v[k]);
                if (ra != rb) {
                    parent[rb] = ra;
                }
            }
        }
    }
    struct Comp {
        std::size_t triangles = 0;
        dvec3 center{0.0};
        double facing = 0.0;
        double nearest = 1e30;
        std::set<std::uint32_t> chunks;
    };
    std::map<std::uint32_t, Comp> comps;
    for (const Tri& t : tris) {
        Comp& c = comps[find(t.v[0])];
        ++c.triangles;
        c.center += (pos[t.v[0]] + pos[t.v[1]] + pos[t.v[2]]) / 3.0;
        c.chunks.insert(t.chunk);
    }
    std::uint32_t ground = 0;
    std::size_t most = 0;
    for (auto& [root, c] : comps) {
        c.center /= static_cast<double>(c.triangles);
        if (c.triangles > most) {
            most = c.triangles;
            ground = root;
        }
    }
    for (const Tri& t : tris) {
        Comp& c = comps[find(t.v[0])];
        for (const std::uint32_t k : t.v) {
            c.facing += math::dot(nrm[k], pos[k] - c.center);
            c.nearest = std::min(c.nearest, length(pos[k]));
        }
    }
    std::size_t cavity_tris = 0, island_tris = 0, cavities = 0, islands = 0, one_chunk_tris = 0, one_chunk = 0;
    std::size_t near_cavity_tris = 0, near_tris = 0;
    std::map<int, std::array<std::size_t, 3>> by_level;  // level: triangles, cavity triangles, chunks all cavity
    std::vector<std::size_t> chunk_cavity(drawn.size(), 0), chunk_tris(drawn.size(), 0);
    for (const Tri& t : tris) {
        const std::uint32_t r = find(t.v[0]);
        ++chunk_tris[t.chunk];
        const bool near = length(pos[t.v[0]]) < 500.0;
        near_tris += near ? 1 : 0;
        if (r != ground && comps[r].facing < 0.0) {
            ++chunk_cavity[t.chunk];
            near_cavity_tris += near ? 1 : 0;
        }
    }
    for (const auto& [root, c] : comps) {
        if (root == ground) {
            continue;
        }
        (c.facing < 0.0 ? cavity_tris : island_tris) += c.triangles;
        (c.facing < 0.0 ? cavities : islands) += 1;
        if (c.facing < 0.0 && c.chunks.size() == 1) {
            one_chunk_tris += c.triangles;
            ++one_chunk;
        }
    }
    std::size_t cavity_chunks = 0, pure_cavity_chunks = 0, total_chunks = 0;
    for (std::size_t c = 0; c < drawn.size(); ++c) {
        auto& row = by_level[drawn[c]->slot.key.level];
        row[0] += chunk_tris[c];
        row[1] += chunk_cavity[c];
        if (chunk_tris[c] == 0) {
            continue;
        }
        ++total_chunks;
        cavity_chunks += chunk_cavity[c] > 0 ? 1 : 0;
        if (chunk_cavity[c] == chunk_tris[c]) {
            ++pure_cavity_chunks;
            ++row[2];
        }
    }
    std::printf(
        "%.4f, %.4f: ground %.0f m above the radius; %zu chunks drawn (%zu with triangles), %u jobs, %.0f ms (sample "
        "%.0f ms CPU)\n",
        lat, lon, lo - p.home->radius, drawn.size(), total_chunks, launched, stream_ms, sample_ms);
    std::printf(
        "triangles %zu: the ground %zu, sealed cavities %zu (%.1f %%) in %zu surfaces, floating rock %zu in %zu\n",
        tris.size(), most, cavity_tris, 100.0 * static_cast<double>(cavity_tris) / static_cast<double>(tris.size()),
        cavities, island_tris, islands);
    std::printf("within 500 m: %zu triangles, %zu in sealed cavities\n", near_tris, near_cavity_tris);
    std::printf("sealed inside one chunk: %zu surfaces, %zu triangles\n", one_chunk, one_chunk_tris);
    {
        // What the renderer draws: each chunk without its sealed cavities (voxel::sealed_cavity_triangles).
        std::size_t drawn_tris = 0, left = 0, t = 0;
        for (std::uint32_t c = 0; c < drawn.size(); ++c) {
            const std::vector<bool> sealed = voxel::sealed_cavity_triangles(drawn[c]->mesh);
            const std::size_t n = drawn[c]->mesh.indices.size() / 3;
            for (std::size_t k = 0; k < n; ++k, ++t) {
                if (!sealed.empty() && sealed[k]) {
                    continue;
                }
                ++drawn_tris;
                const std::uint32_t r = find(tris[t].v[0]);
                left += r != ground && comps[r].facing < 0.0 ? 1 : 0;
            }
        }
        std::printf(
            "the renderer draws %zu triangles (the chunks' own sealed cavities skipped); sealed among them %zu\n",
            drawn_tris, left);
    }
    std::printf("chunks with cavity triangles %zu, chunks of nothing but cavities %zu\n", cavity_chunks,
                pure_cavity_chunks);
    // Where the chunks without triangles are: their centers' depth below the ground (the field's, along the radius).
    std::map<int, int> empty_depth;  // bucket of 50 m: count
    for (std::size_t c = 0; c < drawn.size(); ++c) {
        if (chunk_tris[c] != 0) {
            continue;
        }
        const auto o = voxel::chunk_origin(drawn[c]->slot.key);
        const double half = 0.5 * static_cast<double>(voxel::chunk_units(drawn[c]->slot.key.level));
        const dvec3 at = dvec3(static_cast<double>(o[0]) + half, static_cast<double>(o[1]) + half,
                               static_cast<double>(o[2]) + half) *
                         voxel::lod0_cell_meters;
        const double ground_r = vs::surface_radius(*p.density, math::normalize(at));
        const double dd = ground_r - length(at);
        ++empty_depth[dd < -1000.0 ? -2 : dd < 0.0 ? -1 : dd < 100.0 ? 0 : dd < 600.0 ? 1 : 2];
    }
    std::printf("chunks without triangles by the depth of their center below the ground (50 m buckets):");
    for (const auto& [bucket, count] : empty_depth) {
        std::printf(" %s %d;",
                    bucket == -2   ? "over 1 km up"
                    : bucket == -1 ? "up to 1 km up"
                    : bucket == 0  ? "0-100 m down"
                    : bucket == 1  ? "100-600 m down"
                                   : "deeper",
                    count);
    }
    std::printf("\n");
    std::printf("| Level | Triangles | In cavities | Chunks all cavity |\n|---|---|---|---|\n");
    for (const auto& [level, row] : by_level) {
        std::printf("| %d | %zu | %zu | %zu |\n", level, row[0], row[1], row[2]);
    }
    // The biggest cavities, nearest first.
    std::vector<const Comp*> list;
    for (const auto& [root, c] : comps) {
        if (root != ground && c.facing < 0.0) {
            list.push_back(&c);
        }
    }
    std::sort(list.begin(), list.end(), [](const Comp* x, const Comp* y) { return x->nearest < y->nearest; });
    for (std::size_t i = 0; i < std::min<std::size_t>(list.size(), 12); ++i) {
        const Comp& c = *list[i];
        const dvec3 at = viewer + c.center;
        const dvec3 n = math::normalize(at);
        std::printf("  cavity %.5f, %.5f  %zu triangles in %zu chunks, nearest %.0f m, %.0f m below the viewer\n",
                    std::asin(n.y) / deg, std::atan2(-n.z, n.x) / deg, c.triangles, c.chunks.size(), c.nearest,
                    length(viewer) - length(at));
    }
}

}  // namespace

int main(int argc, char** argv) {
    Args a;
    int i = 1;
    if (argc > 1 && argv[1][0] != '-') {
        a.mode = argv[1];
        i = 2;
    }
    for (; i + 1 < argc; i += 2) {
        const std::string k = argv[i];
        const char* v = argv[i + 1];
        if (k == "--scale") {
            a.scale = std::strtod(v, nullptr);
        } else if (k == "--terrain") {
            a.terrain = v;
        } else if (k == "--type") {
            a.type = v;
        } else if (k == "--disable") {
            a.disable = v;
        } else if (k == "--biomes") {
            a.biomes = v;
        } else if (k == "--cache") {
            a.cache = v;
        } else if (k == "--erosion-out") {
            a.erosion_out = v;
        } else if (k == "--find") {
            a.find = v;
        } else if (k == "--index") {
            a.index = static_cast<int>(std::strtol(v, nullptr, 10));
        } else if (k == "--sea") {
            a.sea = static_cast<int>(std::strtol(v, nullptr, 10));
        } else if (k == "--descent") {
            a.descent = static_cast<int>(std::strtol(v, nullptr, 10));
        } else if (k == "--specialize") {
            a.specialize = static_cast<int>(std::strtol(v, nullptr, 10));
        } else if (k == "--caves") {
            a.caves = static_cast<int>(std::strtol(v, nullptr, 10));
        } else if (k == "--lat") {
            a.lat = std::strtod(v, nullptr);
        } else if (k == "--lon") {
            a.lon = std::strtod(v, nullptr);
        } else if (k == "--size-km") {
            a.size_km = std::strtod(v, nullptr);
        } else if (k == "--res") {
            a.res = static_cast<int>(std::strtol(v, nullptr, 10));
        } else if (k == "--tile") {
            a.tile = static_cast<int>(std::strtol(v, nullptr, 10));
        } else if (k == "--count") {
            a.count = static_cast<int>(std::strtol(v, nullptr, 10));
        } else if (k == "--heading") {
            a.heading = std::strtod(v, nullptr);
        } else if (k == "--out") {
            a.out = v;
        } else {
            fail("unknown option " + k);
        }
    }
    if (a.mode == "preview") {
        preview(a);
    } else if (a.mode == "mouths") {
        mouths(a);
    } else if (a.mode == "views") {
        views(a);
    } else if (a.mode == "stream") {
        stream(a);
    } else if (a.mode == "chunks") {
        chunks(a);
    } else if (a.mode == "probe") {
        Planet pl = make_planet(a);
        const dvec3 up = direction(a.lat, a.lon);
        const dvec3 east = math::normalize(math::cross(dvec3(0.0, 1.0, 0.0), up));
        const dvec3 north = math::cross(up, east);
        for (int j = 3; j >= -3; --j) {
            for (int col = -3; col <= 3; ++col) {
                const dvec3 n = math::normalize(up * pl.home->radius + east * (3.0 * col) + north * (3.0 * j));
                std::printf("%8.2f", vs::surface_radius(*pl.density, n) - pl.home->radius);
            }
            std::printf("\n");
        }
    } else if (a.mode == "enclosed") {
        enclosed(a);
    } else {
        fail("the mode is stream, chunks, preview, mouths, views or enclosed");
    }
    return 0;
}
