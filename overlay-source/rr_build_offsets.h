/* ROB RUN / Steam 4262460 / local build fingerprinted 2026-12-22 (Steam buildid 27598886).
 * Fresh IL2CPP metadata-v39 dump from the installed x64 build:
 *   GameAssembly.dll 133299200 bytes, SHA-256
 *     BA1F6C3E1CE673A6339699D5DB6721707B1417937DC07992E5F889A75F784E22
 *   global-metadata.dat 30177304 bytes (0x1CC7818), SHA-256
 *     B5959723F2F09BD2200253AB4FF5D95482997F37E06A33EE7C35D49175FCDB70
 *   PE timestamp 0x6B2A7FCF, SizeOfImage 0x81F7000
 *   CodeRegistration 0x185E92930, MetadataRegistration 0x186BCB610
 *
 * Managed instance offsets in this file were checked against that dump; every
 * entry was unchanged from the 2026-12-18 build (the dump diff only moved
 * network/config members that this overlay does not read). Static
 * Il2CppClass* slot RVAs are not established for this binary, so the active
 * candidates are deliberately zero (the current code uses validated runtime
 * discovery instead). Do not revive old RVAs without matching-binary and
 * live-class evidence.
 *
 * Unity GOM RVA is in UnityPlayer.dll, not GameAssembly.dll. The installed
 * UnityPlayer is byte-identical to the 2026-12-18 build: 6000.3.29.9884414,
 * SHA-256 410852B9EFC50A720BBA9B110930E7D1AB9DBB00F35499B4F84E3D1172F093F1;
 * keep its candidate separate from the GameAssembly fingerprint above.
 */
#ifndef RR_BUILD_OFFSETS_H
#define RR_BUILD_OFFSETS_H
#define RR_BUILD_GAME_MODEL 0xE0u /* Game.GameModel */
#define RR_BUILD_CINEMACHINE_BRAIN_STATE 0x90u /* CinemachineBrain.m_CameraState */
#define RR_BUILD_CAMERA_STATE_LENS_FOV 0x00u /* CameraState.Lens.FieldOfView */
#define RR_BUILD_CAMERA_STATE_RAW_POSITION 0x70u /* CameraState.RawPosition */
#define RR_BUILD_CHAR_DATA 0x40u /* BattleCharacterModel.Data */
#define RR_BUILD_CHAR_STATE 0x1E8u
#define RR_BUILD_DATA_COMMON 0x20u /* BattleCharacterData.CommonData */
#define RR_BUILD_COMMON_KNOCKOUT_END_TS 0x158u
#define RR_BUILD_COMMON_KNOCKDOWN_END_TS 0x188u
#define RR_BUILD_BATTLE_OVERLAY_MODEL 0x438u /* BattleModel.<OverlayModel> */
#define RR_BUILD_OVERLAY_DICT 0x10u /* OverlayModel._overlayDict */
#define RR_BUILD_OVERLAY_STATUS 0x1Cu /* CharacterOverlayModel.<Status> */
#define RR_BUILD_CHAR_STANCE 0x1F8u
#define RR_BUILD_CHAR_PBM 0x260u
#define RR_BUILD_CHAR_INVEH 0x1D0u
#define RR_BUILD_VOICE_ROOM 0x630u
#define RR_BUILD_PLAYER_SLOTS 0x4D0u
#define RR_BUILD_SF_CAMERA 0u
#define RR_BUILD_SF_WORLD_ENTITIES 0u
#define RR_BUILD_SF_CHARACTER 0u
#define RR_BUILD_SF_GAME_MODELS 0u
#define RR_BUILD_SF_WEAPONS 0u
#define RR_UNITY_GOM_RVA 0x2277BB8u /* UnityPlayer RVA */
#define RR_BUILD_BU_AIM_UPDATER 0x1C0u
/* Static-field slot RVAs remain deliberately zero until re-derived for this
 * exact binary. */
#endif
