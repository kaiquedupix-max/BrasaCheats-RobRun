# ROB RUN external ESP overlay evidence

Read-only in-process reader. Screen: 0x0. Entities: 0. actor state age: 1000000000.000 ms.

- Camera instance=0x0 klass=0x0; position=(0.000000,0.000000,0.000000).
- Basis raw: forward=(0.000000,0.000000,0.000000), right=(0.000000,0.000000,0.000000), up=(0.000000,0.000000,0.000000).
- Basis norms=(0.000000, 0.000000, 0.000000), dots=(0.000000, 0.000000, 0.000000).
- FOV=0.000 degrees, fov_source=0; updater=0x0 brain=0x0 Dutch=0.0000 CorrectedOrientation=(0.00000,0.00000,0.00000,0.00000).

| Gate | Result | Evidence |
|---|---|---|
| G1 camera | FAIL | address=0x0 aligned=no pos_nonzero=no norms=(0.00000,0.00000,0.00000) dots=(0.00000,0.00000,0.00000) |
| G2 FOV | FAIL | 0.000 degrees, fov_source=0 |
| G3 local projection | FAIL | transform root=(0.000000,0.000000,0.000000), head anchor=(0.000000,1.800000,0.000000), screen=(0.00,0.00), central bounds=[0.0..0.0]x[0.0..0.0] |
- G3 anchor diagnostic: root=(rejected -1.00,-1.00); torso +0.90m=(rejected -1.00,-1.00); head +1.80m=(rejected -1.00,-1.00).
| G4 projection sanity | FAIL | ahead=(0.00,0.00) at 15m; behind rejected=no |
| G5 overlay | FAIL | D3D11 composition swapchain=yes alpha=yes frame_presented=yes |
- Current projected boxes submitted to ImGui draw list: 0.
| G6 scaling | FAIL | nearer height=0.00 px, farther height=0.00 px, entities=0 |
| G7 performance | FAIL | FPS=0.00, entities=0, actor state age=1000000000.000 ms (<50 required) |

## First projected entities

| Address | World (x,y,z) | Screen (x,y) |
|---|---|---|
