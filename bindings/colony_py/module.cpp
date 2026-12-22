#include <colony/agents/Agent.hpp>
#include <colony/sim/Command.hpp>
#include <colony/sim/CommandLog.hpp>
#include <colony/sim/Runner.hpp>
#include <colony/sim/Simulation.hpp>
#include <colony/sim/Snapshot.hpp>
#include <colony/tasks/Task.hpp>
#include <colony/world/MapLoader.hpp>
#include <colony/world/Tile.hpp>
#include <colony/world/World.hpp>

#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace py = pybind11;

namespace {
colony::world::World unwrap_loaded_world(
    std::variant<colony::world::World, colony::world::MapParseError> result) {
  if (auto *world = std::get_if<colony::world::World>(&result)) {
    return std::move(*world);
  }
  const auto err = std::get<colony::world::MapParseError>(result);
  const std::string msg(colony::world::MapLoader::to_string(err));
  if (err == colony::world::MapParseError::FileNotFound) {
    throw std::runtime_error(msg);
  }
  throw std::invalid_argument(msg);
}

// Лише для ручної перевірки GUI (чекліст 7G, п. 11). Якщо задано змінну
// середовища COLONY_DEBUG_FAIL_AT_TICK=N, Runner один раз кидає виняток на такті
// >= N: він переходить у стан Error, а після Reset працює далі. Основний
// контракт це не змінює: без змінної hook порожній.
colony::sim::Runner::TickHook debug_fail_hook_from_env() {
  const char *raw = std::getenv("COLONY_DEBUG_FAIL_AT_TICK");
  if (raw == nullptr || *raw == '\0') {
    return {};
  }
  char *end = nullptr;
  const auto fail_tick = std::strtoull(raw, &end, 10);
  if (end == raw || *end != '\0') {
    return {};
  }
  auto fired = std::make_shared<std::atomic<bool>>(false);
  return [fail_tick, fired](std::uint64_t tick) {
    if (tick >= fail_tick && !fired->exchange(true)) {
      throw std::runtime_error("debug: injected failure at tick " +
                               std::to_string(tick));
    }
  };
}
} // namespace

PYBIND11_MODULE(colony_py, m) {
  m.doc() =
      "Python bindings for colony simulation runner and immutable snapshots";
  m.attr("CONTRACT_VERSION") = 1;

  using colony::agents::Agent;
  using colony::sim::AgentSnapshot;
  using colony::sim::CancelTask;
  using colony::sim::Command;
  using colony::sim::CommandLog;
  using colony::sim::CommandReceiptSnapShot;
  using colony::sim::MarkDirective;
  using colony::sim::ResourceTileSnapshot;
  using colony::sim::Runner;
  using colony::sim::RunnerState;
  using colony::sim::SetBalance;
  using colony::sim::SimulationConfig;
  using colony::sim::Snapshot;
  using colony::sim::StaticMap;
  using colony::sim::StatsSnapshot;
  using colony::sim::TaskSnapshot;
  using colony::tasks::TaskId;
  using colony::tasks::TaskPriority;
  using colony::util::Cell;
  using colony::world::MapLoader;
  using colony::world::ResourceType;
  using colony::world::TerrainType;
  using colony::world::Tile;
  using colony::world::World;
  using CellCoord = decltype(Cell::x);

  py::enum_<RunnerState>(m, "RunnerState")
      .value("Idle", RunnerState::Idle)
      .value("Running", RunnerState::Running)
      .value("Paused", RunnerState::Paused)
      .value("Stopped", RunnerState::Stopped)
      .value("Error", RunnerState::Error);
  py::enum_<TerrainType>(m, "TerrainType")
      .value("Ground", TerrainType::Ground)
      .value("Wall", TerrainType::Wall)
      .value("Storage", TerrainType::Storage);
  py::enum_<ResourceType>(m, "ResourceType")
      .value("NONE", ResourceType::None)
      .value("Food", ResourceType::Food)
      .value("Wood", ResourceType::Wood);
  py::enum_<TaskPriority>(m, "TaskPriority")
      .value("Normal", TaskPriority::Normal)
      .value("Directive", TaskPriority::Directive);
  py::class_<Cell>(m, "Cell")
      .def(py::init([](CellCoord x, CellCoord y) { return Cell{x, y}; }),
           py::arg("x") = CellCoord{0}, py::arg("y") = CellCoord{0})
      .def_readwrite("x", &Cell::x)
      .def_readwrite("y", &Cell::y)
      .def("__eq__", [](const Cell &a, const Cell &b) { return a == b; })
      .def("__hash__",
           [](const Cell &c) {
             const std::size_t hx = std::hash<CellCoord>{}(c.x);
             const std::size_t hy = std::hash<CellCoord>{}(c.y);
             return hx ^ (hy + static_cast<std::size_t>(0x9e3779b97f4a7c15ULL) +
                          (hx << 6) + (hx >> 2));
           })
      .def("__repr__", [](const Cell &c) {
        return "Cell(x=" + std::to_string(c.x) + ", y=" + std::to_string(c.y) +
               ")";
      });
  py::class_<TaskId>(m, "TaskId")
      .def(py::init<std::uint32_t>(), py::arg("value"))
      .def("value", &TaskId::value)
      .def("is_valid", &TaskId::is_valid)
      .def("__eq__", [](const TaskId &a, const TaskId &b) { return a == b; })
      .def("__repr__", [](const TaskId &id) {
        return "TaskId(" + std::to_string(id.value()) + ")";
      });
  py::class_<Tile>(m, "Tile")
      .def(py::init<>())
      .def_readwrite("terrain", &Tile::terrain)
      .def_readwrite("resource", &Tile::resource)
      .def_readwrite("resource_amount", &Tile::resource_amount)
      .def("is_walkable", &Tile::is_walkable)
      .def("has_resource", &Tile::has_resource);
  py::class_<World>(m, "World")
      .def(py::init<std::size_t, std::size_t, Cell>(), py::arg("width"),
           py::arg("height"), py::arg("start_position") = Cell{0, 0})
      .def("width", &World::width)
      .def("height", &World::height)
      .def("in_bounds", &World::in_bounds, py::arg("cell"))
      .def("start_position", &World::start_position)
      .def("set_start_position", &World::set_start_position, py::arg("cell"))
      .def("stored_food", &World::stored_food)
      .def("stored_wood", &World::stored_wood)
      .def("add_stored_food", &World::add_stored_food, py::arg("amount"))
      .def("add_stored_wood", &World::add_stored_wood, py::arg("amount"))
      .def("check_invariants", &World::check_invariants)
      .def(
          "get_tile",
          [](const World &self, Cell cell) { return self.at(cell); },
          py::arg("cell"))
      .def(
          "set_tile",
          [](World &self, Cell cell, TerrainType terrain, ResourceType resource,
             std::uint32_t resource_amount) {
            if (!self.in_bounds(cell)) {
              throw std::out_of_range("cell is out of bounds");
            }
            Tile &tile = self[cell];
            tile.terrain = terrain;
            tile.resource = resource;
            tile.resource_amount = resource_amount;
          },
          py::arg("cell"), py::arg("terrain"),
          py::arg("resource") = ResourceType::None,
          py::arg("resource_amount") = 0u);
  py::class_<MapLoader>(m, "MapLoader")
      .def_static(
          "load_from_string",
          [](const std::string &content) {
            return unwrap_loaded_world(MapLoader::load_from_string(content));
          },
          py::arg("content"))
      .def_static(
          "load_from_file",
          [](const std::string &filepath) {
            return unwrap_loaded_world(MapLoader::load_from_file(filepath));
          },
          py::arg("filepath"), py::call_guard<py::gil_scoped_release>());
  py::class_<Agent>(m, "Agent")
      .def(py::init<std::uint32_t, Cell>(), py::arg("id"), py::arg("position"))
      .def("id", &Agent::id)
      .def("position", &Agent::position)
      .def("is_alive", &Agent::is_alive)
      .def("has_resource", &Agent::has_resource);
  py::class_<SimulationConfig>(m, "SimulationConfig")
      .def(py::init<>())
      .def_readwrite("max_agents", &SimulationConfig::max_agents)
      .def_readwrite("initial_food_weight",
                     &SimulationConfig::initial_food_weight)
      .def_readwrite("hunger_rate", &SimulationConfig::hunger_rate)
      .def_readwrite("food_regrowth_interval",
                     &SimulationConfig::food_regrowth_interval)
      .def_readwrite("food_regrowth_amount",
                     &SimulationConfig::food_regrowth_amount)
      .def_readwrite("max_tile_food", &SimulationConfig::max_tile_food)
      .def_readwrite("birth_food_cost", &SimulationConfig::birth_food_cost)
      .def_readwrite("birth_wood_cost", &SimulationConfig::birth_wood_cost);
  py::class_<MarkDirective>(m, "MarkDirective")
      .def(py::init([](Cell cell) { return MarkDirective{cell}; }),
           py::arg("cell"))
      .def_readonly("cell", &MarkDirective::cell_);
  py::class_<CancelTask>(m, "CancelTask")
      .def(py::init([](TaskId id) { return CancelTask{id}; }),
           py::arg("task_id"))
      .def(py::init([](std::uint32_t id) { return CancelTask{TaskId{id}}; }),
           py::arg("task_id"))
      .def_readonly("task_id", &CancelTask::task_id_);
  py::class_<SetBalance>(m, "SetBalance")
      .def(py::init([](std::uint32_t food_weight) {
             return SetBalance{food_weight};
           }),
           py::arg("food_weight"))
      .def_readonly("food_weight", &SetBalance::food_weight_);
  py::class_<CommandLog>(m, "CommandLog")
      .def(
          "commands_for_tick",
          [](const CommandLog &self, std::uint64_t tick) {
            const auto entries = self.commands_for_tick(tick);
            std::vector<Command> out;
            out.reserve(entries.size());
            for (const auto &entry : entries) {
              out.push_back(entry.command_);
            }
            return out;
          },
          py::arg("tick"));
  py::class_<StaticMap, std::shared_ptr<StaticMap>>(m, "StaticMap")
      .def_readonly("width", &StaticMap::width)
      .def_readonly("height", &StaticMap::height)
      .def_readonly("seed", &StaticMap::seed)
      .def_readonly("start_position", &StaticMap::start_position)
      .def_readonly("terrain", &StaticMap::terrain)
      .def_readonly("storage_cells", &StaticMap::storage_cells);
  py::class_<AgentSnapshot>(m, "AgentSnapshot")
      .def_readonly("id", &AgentSnapshot::id)
      .def_readonly("position", &AgentSnapshot::position)
      .def_readonly("hunger", &AgentSnapshot::hunger)
      .def_readonly("carrying_resource", &AgentSnapshot::carrying_resource)
      .def_readonly("carrying_amount", &AgentSnapshot::carrying_amount);
  py::class_<ResourceTileSnapshot>(m, "ResourceTileSnapshot")
      .def_readonly("position", &ResourceTileSnapshot::position)
      .def_readonly("resource", &ResourceTileSnapshot::resource)
      .def_readonly("amount", &ResourceTileSnapshot::amount);
  py::class_<TaskSnapshot>(m, "TaskSnapshot")
      .def_readonly("id", &TaskSnapshot::id)
      .def_readonly("target_cell", &TaskSnapshot::target_cell)
      .def_readonly("priority", &TaskSnapshot::priority)
      .def_readonly("resource", &TaskSnapshot::resource)
      .def_readonly("claimed_by", &TaskSnapshot::claimed_by);
  py::class_<CommandReceiptSnapShot>(m, "CommandReceiptSnapshot")
      .def_readonly("command_id", &CommandReceiptSnapShot::command_id)
      .def_readonly("applied_tick", &CommandReceiptSnapShot::applied_tick)
      .def_readonly("accepted", &CommandReceiptSnapShot::accepted)
      .def_readonly("reason", &CommandReceiptSnapShot::reason);
  py::class_<StatsSnapshot>(m, "StatsSnapshot")
      .def_readonly("alive_agents", &StatsSnapshot::alive_agents)
      .def_readonly("dead_agents", &StatsSnapshot::dead_agents)
      .def_readonly("born_agents", &StatsSnapshot::born_agents)
      .def_readonly("food_gathered", &StatsSnapshot::food_gathered)
      .def_readonly("wood_gathered", &StatsSnapshot::wood_gathered)
      .def_readonly("state_hash", &StatsSnapshot::state_hash);
  py::class_<Snapshot, std::shared_ptr<Snapshot>>(m, "Snapshot")
      .def_readonly("run_id", &Snapshot::run_id)
      .def_readonly("tick", &Snapshot::tick)
      .def_readonly("food_weight", &Snapshot::food_weight)
      .def_readonly("stored_food", &Snapshot::stored_food)
      .def_readonly("stored_wood", &Snapshot::stored_wood)
      .def_readonly("agents", &Snapshot::agents)
      .def_readonly("resource_tiles", &Snapshot::resource_tiles)
      .def_readonly("tasks", &Snapshot::tasks)
      .def_readonly("recent_receipts", &Snapshot::recent_receipts)
      .def_readonly("stats", &Snapshot::stats);
  py::class_<Runner>(m, "Runner")
      .def(py::init([](World world, std::vector<Agent> agents,
                       std::uint64_t seed, SimulationConfig config,
                       double ticks_per_second) {
             return std::make_unique<Runner>(
                 std::move(world), std::move(agents), seed, config,
                 ticks_per_second, debug_fail_hook_from_env());
           }),
           py::arg("world"), py::arg("agents"), py::arg("seed") = 0u,
           py::arg("config") = SimulationConfig{},
           py::arg("ticks_per_second") = 10.0)
      .def("start", &Runner::start, py::call_guard<py::gil_scoped_release>())
      .def("stop", &Runner::stop, py::call_guard<py::gil_scoped_release>())
      .def("pause", &Runner::pause, py::call_guard<py::gil_scoped_release>())
      .def("resume", &Runner::resume, py::call_guard<py::gil_scoped_release>())
      .def("reset", &Runner::reset, py::call_guard<py::gil_scoped_release>())
      .def("set_ticks_per_second", &Runner::set_ticks_per_second,
           py::arg("tps"), py::call_guard<py::gil_scoped_release>())
      .def(
          "enqueue_command",
          [](Runner &self, Command command) {
            return self.enqueue_command(std::move(command));
          },
          py::arg("command"), py::call_guard<py::gil_scoped_release>())
      .def(
          "static_map",
          [](const Runner &self) -> std::shared_ptr<StaticMap> {
            return std::const_pointer_cast<StaticMap>(self.static_map());
          },
          py::call_guard<py::gil_scoped_release>())
      .def(
          "latest_snapshot",
          [](const Runner &self) -> std::shared_ptr<Snapshot> {
            return std::const_pointer_cast<Snapshot>(self.latest_snapshot());
          },
          py::call_guard<py::gil_scoped_release>())
      .def("recorded_log", &Runner::recorded_log,
           py::call_guard<py::gil_scoped_release>())
      .def("state", &Runner::state)
      .def("ticks_per_second", &Runner::ticks_per_second)
      .def("error_message", &Runner::error_message)
      .def("run_id", &Runner::run_id)
      .def(
          "__enter__", [](Runner &self) -> Runner & { return self; },
          py::return_value_policy::reference_internal)
      .def("__exit__", [](Runner &self, const py::object &, const py::object &,
                          const py::object &) {
        py::gil_scoped_release release;
        self.stop();
        return false;
      });
}