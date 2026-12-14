# Rob Run Stage 2 skeleton evidence

ActorStateTable version=0, entities=0, overlay FPS=39.98, screen=0x0.

## Runtime path

- BattleModel=0x0; directly validated BattleEntitiesUpdater=0x0 -> +0x110 view dictionary=0x0 (parent BattleUpdater unresolved).
- View dictionary count=0; model dictionary count=0; views sampled=0.
- Head trace: entity=0x0, view=0x0 -> animation=0x0 -> head refs=0x0, torso refs=0x0.
- Managed Transform slots: head+0x28=0x0, head+0x20=0x0, torso+0x30=0x0, torso+0x28=0x0, torso+0x20=0x0.
- Native Transform pointers: 0x0, 0x0, 0x0, 0x0, 0x0. Selected hierarchy=0x0; head native=0x0 index=0.

## Gates

| Gate | Result | Measured evidence |
|---|---|---|
| S1 updater chain | FAIL | BattleUpdater=0x0, validated EntitiesUpdater=0x0, view dictionary=0x0, view=0 model=0 delta=0 (count delta is diagnostic; exact runtime dictionaries differ) |
| S2 animation and refs | FAIL | views=0, Animation klass=0 (0%), non-null head/torso=0 (0%), minimum 90% |
| S3 index/pointer validation | FAIL | 0/0 passed (0%), minimum 95%; checks run every writer bone refresh |
| S4 mapped rig | FAIL | best map=0/22, head mapped=no, mapped rigs=0/0 |
| S5 chain sanity | FAIL | valid=0 checked=0; head-pelvis 0.9..2.2m and mapped adjacent links 0.05..0.8m |
| S6 head in own box | FAIL | 0/0 real heads project into the box top third |
| S7 local head projection | FAIL | screen=(-1.00,-1.00), central bounds=[0.0..0.0]x[0.0..0.0] |
| S8 performance | FAIL | skeleton=on, FPS=39.98, entities=0 (minimum 30) |

## Joint map

- M_spine_1_jnt: runtime index 0
- M_spine_2_jnt: runtime index 0
- M_spine_3_jnt: runtime index 0
- M_neck_jnt: runtime index 0
- M_head_1_jnt: runtime index 0
- M_head_2_jnt: runtime index 0
- L_arm_0_jnt: runtime index 0
- L_arm_1_jnt: runtime index 0
- L_arm_2_jnt: runtime index 0
- L_arm_3_jnt: runtime index 0
- R_arm_0_jnt: runtime index 0
- R_arm_1_jnt: runtime index 0
- R_arm_2_jnt: runtime index 0
- R_arm_3_jnt: runtime index 0
- L_leg_1_jnt: runtime index 0
- L_leg_2_jnt: runtime index 0
- L_leg_3_jnt: runtime index 0
- L_foot_1_jnt: runtime index 0
- R_leg_1_jnt: runtime index 0
- R_leg_2_jnt: runtime index 0
- R_leg_3_jnt: runtime index 0
- R_foot_1_jnt: runtime index 0

## Full head trace

- Entity address=0x0; native head=0x0; index=0.
- World=(0.000000, 0.000000, 0.000000); screen=(rejected -1.00, rejected -1.00).
- Hierarchy source: native Transform +0x28=hierarchy; +0x30=index; hierarchy +0x10=count, +0x18=TRS array, +0x20=parent array, +0x30=native pointer array.
- TRS composition uses 0x30-byte records; reads are chunked at 84 records; parent traversal rejects cycles, non-finite coordinates, and |position| > 100000.
- Unverified fallback poses retained for 0 entities; fallback geometry is not drawn as a real skeleton.
