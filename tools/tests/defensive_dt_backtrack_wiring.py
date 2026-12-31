from pathlib import Path
r = Path(__file__).resolve().parents[2]
def read(p): return (r/p).read_text()

owner = read('src/network/tick_shift_command_owner.cpp')
state = read('src/client/commands_script_state.cpp')
hdr = read('include/skeet/network/tick_shift_runtime.hpp')
ts_owner = read('src/client/tick_shift_runtime_owner.cpp')

# Task 1: native defensive peek also traces backtrack records.
for text in ('bindings.players->find(std::uint32_t(index))',
             'cached->history.count',
             'cached->history.at(age)',
             'header.simulation_tick',
             'record_age < -2 || record_age > 32',
             'record.matrices[0].rows[0][3]',
             'trace_pose(header.origin, head)'):
    assert text in owner, text
# Live-model check remains the first fast path.
assert owner.index('trace_pose(predicted_origin, predicted_head)') < owner.index('trace_pose(header.origin, head)')
# Origin is restored after every pose trace (trace_pose restores live origin).
assert 'store(enemy, offsets.origin_146c, origin);' in owner
# Players cache is wired into the tick-shift bindings.
assert 'client::PlayerStateCache* players = nullptr;' in hdr
assert '&h.players().cache()' in ts_owner

# Task 2: Lua force_defensive survives tick-shift phase5.
assert 'const bool lua_forced = (owner.command_flags & 0x80000u) != 0;' in owner
assert 'if (lua_forced ||' in owner
# Stale bit is dropped at script capture so apply only re-sets it on a
# write this command (no stickiness across ticks).
assert 'flags &= ~0x80000u;' in state
assert 'std::uint32_t& scheduler_flags) noexcept;\nvoid apply_script_command' in read('include/skeet/client/commands.hpp') or \
    'std::uint32_t& scheduler_flags' in read('include/skeet/client/commands.hpp').split('capture_script_command')[1].split('apply_script_command')[0]

print('fix110: backtrack peek traces + Lua force_defensive preserved in DT phase5')
