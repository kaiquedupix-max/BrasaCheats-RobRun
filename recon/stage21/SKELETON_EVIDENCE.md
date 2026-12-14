# Rob Run Stage 2 skeleton evidence

ActorStateTable version=28, entities=3, overlay FPS=248.95, screen=1920x1080.

## Runtime path

- BattleModel=0x15DBF830000; directly validated BattleEntitiesUpdater=0x15D922C9600 -> +0x110 view dictionary=0x15D858D93C0 (parent BattleUpdater unresolved).
- View dictionary count=12; model dictionary count=2; views sampled=3.
- Head trace: entity=0x0, view=0x0 -> animation=0x0 -> head refs=0x0, torso refs=0x0.
- Managed Transform slots: head+0x28=0x0, head+0x20=0x0, torso+0x30=0x0, torso+0x28=0x0, torso+0x20=0x0.
- Native Transform pointers: 0x0, 0x0, 0x0, 0x0, 0x0. Selected hierarchy=0x0; head native=0x0 index=0.

## Gates

| Gate | Result | Measured evidence |
|---|---|---|
| S1 updater chain | PASS | BattleUpdater=0x0, validated EntitiesUpdater=0x15D922C9600, view dictionary=0x15D858D93C0, view=12 model=2 delta=10 (count delta is diagnostic; exact runtime dictionaries differ) |
| S2 animation and refs | PASS | views=3, Animation klass=3 (100%), non-null head/torso=3 (100%), minimum 90% |
| S3 index/pointer validation | FAIL | 0/0 passed (0%), minimum 95%; checks run every writer bone refresh |
| S4 mapped rig | FAIL | best map=0/22, head mapped=no, mapped rigs=0/3 |
| S5 chain sanity | PASS | valid=3 checked=3; head-pelvis 0.9..2.2m and mapped adjacent links 0.05..0.8m |
| S6 head in own box | FAIL | 0/0 real heads project into the box top third |
| S7 local head projection | FAIL | screen=(-1.00,-1.00), central bounds=[576.0..1344.0]x[324.0..756.0] |
| S8 performance | FAIL | skeleton=on, FPS=248.95, entities=3 (minimum 30) |

## Joint map

- M_spine_1_jnt: runtime index -1
- M_spine_2_jnt: runtime index -1
- M_spine_3_jnt: runtime index -1
- M_neck_jnt: runtime index -1
- M_head_1_jnt: runtime index -1
- M_head_2_jnt: runtime index -1
- L_arm_0_jnt: runtime index -1
- L_arm_1_jnt: runtime index -1
- L_arm_2_jnt: runtime index -1
- L_arm_3_jnt: runtime index -1
- R_arm_0_jnt: runtime index -1
- R_arm_1_jnt: runtime index -1
- R_arm_2_jnt: runtime index -1
- R_arm_3_jnt: runtime index -1
- L_leg_1_jnt: runtime index -1
- L_leg_2_jnt: runtime index -1
- L_leg_3_jnt: runtime index -1
- L_foot_1_jnt: runtime index -1
- R_leg_1_jnt: runtime index -1
- R_leg_2_jnt: runtime index -1
- R_leg_3_jnt: runtime index -1
- R_foot_1_jnt: runtime index -1

## Full head trace

- Entity address=0x0; native head=0x0; index=0.
- World=(0.000000, 0.000000, 0.000000); screen=(rejected -1.00, rejected -1.00).
- Hierarchy source: native Transform +0x28=hierarchy; +0x30=index; hierarchy +0x10=count, +0x18=TRS array, +0x20=parent array, +0x30=native pointer array.
- TRS composition uses 0x30-byte records; reads are chunked at 84 records; parent traversal rejects cycles, non-finite coordinates, and |position| > 100000.
- Unverified fallback poses retained for 0 entities; fallback geometry is not drawn as a real skeleton.
