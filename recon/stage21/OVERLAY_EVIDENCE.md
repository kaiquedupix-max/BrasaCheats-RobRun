# ROB RUN external ESP overlay evidence

Read-only in-process reader. Screen: 1920x1080. Entities: 3. actor state age: 5.204 ms.

- Camera instance=0x15DE21049A0 klass=0x15B524C1440; position=(257.400726,12.055557,98.098656).
- Basis raw: forward=(0.524871,-0.030631,0.850630), right=(0.851030,-0.000000,-0.525118), up=(0.016085,0.999531,0.026068).
- Basis norms=(1.000000, 1.000000, 1.000000), dots=(0.000000, 0.000000, 0.000000).
- FOV=60.000 degrees, fov_source=1; updater=0x0 brain=0x15DE1F22700 Dutch=0.0000 CorrectedOrientation=(-0.01474,-0.27289,0.00418,-0.96192).

| Gate | Result | Evidence |
|---|---|---|
| G1 camera | PASS | address=0x15DE21049A0 aligned=yes pos_nonzero=yes norms=(1.00000,1.00000,1.00000) dots=(0.00000,0.00000,0.00000) |
| G2 FOV | PASS | 60.000 degrees, fov_source=1 |
| G3 local projection | PASS | transform root=(258.036743,10.381426,99.986366), head anchor=(258.036743,12.181426,99.986366), screen=(742.57,450.49), central bounds=[576.0..1344.0]x[324.0..756.0] |
- G3 anchor diagnostic: root=(748.59,1298.22); torso +0.90m=(745.62,880.31); head +1.80m=(742.57,450.49).
| G4 projection sanity | PASS | ahead=(960.00,540.00) at 15m; behind rejected=yes |
| G5 overlay | PASS | D3D11 composition swapchain=yes alpha=yes frame_presented=yes |
- Current projected boxes submitted to ImGui draw list: 0.
| G6 scaling | FAIL | nearer height=0.00 px, farther height=0.00 px, entities=3 |
| G7 performance | FAIL | FPS=248.95, entities=3, actor state age=5.204 ms (<50 required) |

## First projected entities

| Address | World (x,y,z) | Screen (x,y) |
|---|---|---|
| 0x15DF5EC7C40 | (208.22240, 12.79193, 190.65128) | (-639.48, 498.31) |
