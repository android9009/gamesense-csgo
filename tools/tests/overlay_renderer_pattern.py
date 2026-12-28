from pathlib import Path
import re

root = Path(__file__).resolve().parents[2]
def read(p): return (root / p).read_text()

# The overlay frame producer's published register (EBX/EDI: ModRM 0x1D/0x3D
# and 0x83/0x87) and its `movss xmm0, [reg+disp32]` displacement (+0xA4 in
# older builds, +0x1F14 in a later one) both changed across Steam builds.
# Pinning either byte made initialization fail on the other builds, so the
# signature wildcards both and candidates are validated by the load/store
# operand identity plus the holder landing in the image's .data:
#   89 ?? ?? ?? ?? ?? F3 0F 10 ?? ?? ?? ?? ?? F3 0F
renderer = read('src/render/startup_renderer.cpp')
block = renderer.split('static constexpr std::array<int, 32> pattern{', 1)[1].split('};', 1)[0]
values = [int(tok, 0) for tok in re.findall(r'-?0x[0-9A-Fa-f]+|-?\d+', block)]
expected = [
    0x8B, 0x0D, -1, -1, -1, -1, 0x85, 0xC9, 0x0F, 0x85, -1, -1, -1, -1, 0xDD, 0xD8,
    0x89, -1, -1, -1, -1, -1, 0xF3, 0x0F, 0x10, -1, -1, -1, -1, -1, 0xF3, 0x0F,
]
assert len(values) == 32, f'expected 32 pattern entries, got {len(values)}'
assert values == expected, f'overlay producer pattern drifted: {values}'
assert 0xA4 not in values and 0x14 not in values and 0x1F not in values, \
    'a build-specific displacement is pinned in the producer pattern again'
assert 'store_modrm == 0x1D || store_modrm == 0x3D' in renderer
assert 'float_modrm == 0x83 || float_modrm == 0x87' in renderer

# Final startup collects candidates from every return-pattern variant and
# keeps only operands landing in the overlay's storage, instead of letting
# the first loose signature throw on ambiguity. Both xref forms are tried,
# the EBX form first.
final = read('src/engine/build_final_startup_bindings.cpp')
assert 'overlay.find_all(variant.pattern)' in final
assert 'overlay.find_all(pattern)' in final
assert 'collect_xref({0x89, 0x1D, -1, -1, -1, -1, 0xF3, 0x0F, 0x10, 0x83}, "EBX/83")' in final
assert 'collect_xref({0x89, 0x3D, -1, -1, -1, -1, 0xF3, 0x0F, 0x10, 0x87}, "EDI/87")' in final
assert 'in_overlay_storage(candidate_stream)' in final
assert 'in_overlay_storage(candidate_matrix)' in final

call_slots = read('include/skeet/engine/overlay_call_slots.hpp')
assert '{0x741A7, 0x24, 0x28}' in call_slots
assert '{0x741BC, 0x28, 0x2C}' in call_slots

# The overlay must not fall back to the old fixed NT offset/identity gate.
header = read('include/skeet/engine/overlay_build.hpp')
assert 'nt_offset = read32(0x3C)' in header
assert '0x6AF24B4E' not in header and '0x6AF66EF3' not in header
assert 'checked_overlay_image(module, identity)' in renderer
assert 'Image checked_overlay(void* pointer)' in final
assert 'return checked(pointer, 0x130' not in final

print('Overlay PE layout, supplied patterns, and supplied call slots are wired')
