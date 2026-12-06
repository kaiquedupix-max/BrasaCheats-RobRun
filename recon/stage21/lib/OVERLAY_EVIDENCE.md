# ROB RUN external ESP overlay evidence

Read-only in-process reader. Screen: 1440x1080. Entities: 7. actor state age: 4254.565 ms.

- Camera instance=0x27560064BD0 klass=0x271824C0DB0; position=(322.265167,11.996085,276.825653).
- Basis raw: forward=(0.981539,-0.180777,0.062449), right=(0.063543,0.000263,-0.997979), up=(0.180395,0.983524,0.011746).
- Basis norms=(1.000000, 1.000000, 1.000000), dots=(0.000000, 0.000000, 0.000000).
- FOV=57.101 degrees, fov_source=3 DEGRADED; updater=0x0 brain=0x274315D8A80 Dutch=0.0153 CorrectedOrientation=(0.06619,0.68147,-0.06211,0.72620).

| Gate | Result | Evidence |
|---|---|---|
| G1 camera | PASS | address=0x27560064BD0 aligned=yes pos_nonzero=yes norms=(1.00000,1.00000,1.00000) dots=(0.00000,0.00000,0.00000) |
| G2 FOV | PASS | 57.101 degrees, fov_source=3 DEGRADED |
| G3 local projection | FAIL | transform root=(322.265167,11.996085,276.825653), head anchor=(322.265167,13.796085,276.825653), screen=(-1.00,-1.00), central bounds=[432.0..1008.0]x[324.0..756.0] |
- G3 anchor diagnostic: root=(rejected -1.00,-1.00); torso +0.90m=(rejected -1.00,-1.00); head +1.80m=(rejected -1.00,-1.00).
| G4 projection sanity | PASS | ahead=(720.00,540.00) at 15m; behind rejected=yes |
| G5 overlay | PASS | D3D11 composition swapchain=yes alpha=yes frame_presented=yes |
- Current projected boxes submitted to ImGui draw list: 0.
| G6 scaling | PASS | nearer height=23.35 px, farther height=7.67 px, entities=7 |
| G7 performance | FAIL | FPS=39.99, entities=7, actor state age=4254.565 ms (<50 required) |

## First projected entities

| Address | World (x,y,z) | Screen (x,y) |
|---|---|---|
