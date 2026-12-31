// The views of one window boundary. What a team sees is built, rounded and turned into JSON once and shared by its
// seats; per seat only the own Operative and the private events are added. A bot gets the rounded view as typed data,
// equal in every value to toPlayerView(wireView(buildPlayerView(...))), without the way through JSON.
//
// Shared parts are immutable, as snapshots are (applyDelta): a bot gets lists of its own, but the records in them are
// those of its team mates. Nothing in a view is an object of the world.
#pragma once

#include <array>

#include "base/base.h"
#include "protocol/snapshot.h"
#include "sim/context.h"
#include "sim/types.h"
#include "sim/view/types.h"

namespace cl::protocol {

/**
 * The Program definitions of a match as its views show them. A definition is frozen when it is compiled and stands in
 * every view of its owner, so it is copied once and its JSON is written once. One object per match. Definitions are held
 * weakly: what is left of those the world has given up is swept as new ones come (base::WeakMap), so a player who commits
 * new Programs for a whole match does not make this grow.
 */
class ShownDefinitions {
 public:
  /** The copy that views show in place of the world's own object. */
  base::Ref<sim::ProgramDef> copyOf(const base::Ref<sim::ProgramDef>& def) const;
  /** The JSON of such a copy. */
  base::Json jsonOf(const base::Ref<sim::ProgramDef>& copy) const;

 private:
  const base::WeakMap<base::Ref<sim::ProgramDef>, base::Ref<sim::ProgramDef>> copies;
  const base::WeakMap<base::Ref<sim::ProgramDef>, base::Json> texts;
};

class WindowViews {
 public:
  WindowViews(base::Ref<sim::MatchContext> ctx, base::Ref<sim::World> world, base::Ref<ShownDefinitions> definitions)
      : ctx(ctx), world(world), definitions(definitions) {}

  /** What a remote client is sent: as wireView(buildPlayerView(ctx, world, seat)). */
  base::Ref<WireViewResult> wire(double seat);
  /** What a bot is given: as toPlayerView of the same. */
  base::Ref<sim::PlayerView> forBot(double seat);

 private:
  /** A team's view at `tick`: commands handed in do not change it, a tick does. */
  struct Team {
    double tick = -1;
    base::Ref<sim::TeamView> raw;
    base::Ref<sim::TeamView> rounded;
    base::Null<base::JsonObject> json = base::none;
  };
  Team& team(double index);
  base::JsonObject json(Team& t);
  base::Ref<sim::SelfView> self(double seat);
  base::Array<sim::ViewEvent> events(Team& t, double seat);

  base::Ref<sim::MatchContext> ctx;
  base::Ref<sim::World> world;
  base::Ref<ShownDefinitions> definitions;
  std::array<Team, 2> teams;
};

}  // namespace cl::protocol
