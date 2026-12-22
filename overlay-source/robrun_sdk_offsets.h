/* Instance field offsets re-verified against the IL2CPP dump of the build
 * installed on 2026-12-22 (IL2CPP metadata 39; GameAssembly 133,299,200 bytes,
 * PE timestamp 0x6B2A7FCF, SizeOfImage 0x81F7000; CodeRegistration
 * 0x185E92930, MetadataRegistration 0x186BCB610). Every entry below was
 * unchanged from the 2026-12-18 build; the dump diff only moved network/config
 * members (ConnectUpdater, NetworkConfig, GameConfigJsonContext, GameConfig)
 * that this overlay does not read. The static-field RVAs in rr_build_offsets.h
 * remain disabled until re-derived for this exact binary.
 *
 * Findings of the 2026-12-18 re-check (still true in the 2026-12-22 dump):
 *   - BattleCharacterSlotData.EOSProductUserId moved 0x40 -> 0x38; .ClanTag
 *     sits at 0x30, so the old "Nickname 0x30" entry was already stale.
 *   - BattleCharacterSlotModel.Nickname is a plain string at 0x20.
 *   - VoiceChatBattleParticipantModel never had HideObjectEntityId (0x64);
 *     the hide link now comes from HideObjectModel._entityId (the occupant).
 *
 * Native Unity layout assumptions (string value at +0x18, dictionary
 * internals) are not covered by the dump and stay as runtime-validated reads.
 */
#ifndef ROBRUN_SDK_OFFSETS_H
#define ROBRUN_SDK_OFFSETS_H
#include "rr_build_offsets.h"

#define RR_OFF_WEM_CONTAINERS            0x20u  /* Models.Models.WorldEntities.WorldEntitiesModel._containers */
#define RR_OFF_WEM_DROPPED_LOOT          0x38u  /* Models.Models.WorldEntities.WorldEntitiesModel._loots */
#define RR_OFF_WEM_VEHICLE_LOOT          0x40u  /* Models.Models.WorldEntities.WorldEntitiesModel._vehicleLoots */
#define RR_OFF_WEM_DOORS                 0x48u  /* Models.Models.WorldEntities.WorldEntitiesModel._doors */
#define RR_OFF_WEM_CARS                  0x60u  /* Models.Models.WorldEntities.WorldEntitiesModel._cars */
#define RR_OFF_WEM_HELICOPTERS           0x68u  /* Models.Models.WorldEntities.WorldEntitiesModel._helicopters */
#define RR_OFF_WEM_HIDE_OBJECTS          0x1B0u  /* Models.Models.WorldEntities.WorldEntitiesModel._hideObjects */
#define RR_OFF_CONTAINER_POS             0x28u  /* Models.Models.Container.ContainerModel.PositionModel */
#define RR_OFF_DOOR_STATE                0x30u  /* Models.Models.Door.DoorModel.State */
#define RR_OFF_DOOR_POS                  0x38u  /* Models.Models.Door.DoorModel.Position */
#define RR_OFF_DOOR_STATE_DATA           0x10u  /* Models.Models.DoorState.DoorStateModel._state */
#define RR_OFF_DROPPED_LOOT_POS          0x28u  /* Models.Models.LootModel.LootModel.InteractPositionModel */
#define RR_OFF_VEHICLE_LOOT_POS          0x28u  /* Models.Models.VehicleLootModel.VehicleLootModel.InteractPositionModel */
#define RR_OFF_POS_X                     0x10u  /* Models.Models.PositionModel.PositionModel.X */
#define RR_OFF_POS_Y                     0x14u  /* Models.Models.PositionModel.PositionModel.Y */
#define RR_OFF_POS_Z                     0x18u  /* Models.Models.PositionModel.PositionModel.Z */
#define RR_OFF_INTERACT_POS_X            0x10u  /* Models.Models.InteractPosition.InteractPositionModel.X */
#define RR_OFF_INTERACT_POS_Y            0x14u  /* Models.Models.InteractPosition.InteractPositionModel.Y */
#define RR_OFF_INTERACT_POS_Z            0x18u  /* Models.Models.InteractPosition.InteractPositionModel.Z */
#define RR_OFF_LOOK_MODEL                0x70u  /* Models.Models.BattleCharacter.BattleCharacterModel.LookDirection */
#define RR_OFF_CHAR_SKELETON             0x138u  /* Models.Models.BattleCharacter.BattleCharacterModel.SkeletonModel */
#define RR_OFF_CHAR_INVEH                RR_BUILD_CHAR_INVEH
#define RR_OFF_CHAR_STATE                RR_BUILD_CHAR_STATE
#define RR_OFF_COMMON_ITEM_IN_HANDS      0xB8u  /* Models.Data.BattleCharacterCommonData.ItemInHands */
#define RR_OFF_INVEH_ID                  0x10u  /* Models.Models.InVehicle.InVehicleModel._entityId */
#define RR_OFF_INVEH_TYPE                0x20u  /* Models.Models.InVehicle.InVehicleModel._vehicleType */
#define RR_OFF_STATE_HIDDEN              0x20u  /* Models.Models.BattleCharacterStateModel.BattleCharacterStateModel._characterHiddenStateModel */
#define RR_OFF_HIDDEN_ID_DATA            0x10u  /* Models.Models.CharacterHideObjectState.CharacterHideObjectStateModel._hideObjectEntityIdData */
#define RR_OFF_HIDE_DESC                 0x18u  /* Models.Models.HideObject.HideObjectModel.Description */
#define RR_OFF_HIDE_DESC_ID              0x20u  /* Models.References.HideObject.LocationHideObjectDescription.EntityId */
#define RR_OFF_HIDE_DESC_POS             0x30u  /* Models.References.HideObject.LocationHideObjectDescription.Position */
#define RR_OFF_HIDE_DESC_TYPE            0x28u  /* Models.References.HideObject.LocationHideObjectDescription.HideObjectDescriptionFunc */
#define RR_OFF_HIDE_OCCUPANT             0x10u  /* Models.Models.HideObject.HideObjectModel._entityId */
#define RR_OFF_HIDE_DESC_ROT             0x3Cu  /* Models.References.HideObject.LocationHideObjectDescription.Orientation */
#define RR_OFF_HIDE_DESC_INTERACT        0x4Cu  /* Models.References.HideObject.LocationHideObjectDescription.InteractPoint */
#define RR_OFF_BATTLE_VOICE_ROOM         RR_BUILD_VOICE_ROOM
#define RR_OFF_BATTLE_PLAYER_SLOTS       RR_BUILD_PLAYER_SLOTS
#define RR_OFF_VOICE_ROOM_PARTICIPANTS   0x38u  /* Game.Global.VoiceChat.VoiceChatRoomModel.ParticipantsModel */
#define RR_OFF_VOICE_STRING_MAP          0x18u  /* Game.Global.VoiceChat.VoiceChatParticipantsModel._participantStringIdToModels */
#define RR_OFF_VOICE_SLOT                0x38u  /* Game.Battle.VoiceChat.VoiceChatBattleParticipantModel.SlotDescription */
/* VoiceChatBattleParticipantModel has no HideObjectEntityId field in this build
 * (nor in the previous one), so the hide-object link is derived from the hide
 * object's own occupant instead of a field that does not exist. */
#define RR_OFF_VOICE_USER_ID             0x18u  /* Game.Global.VoiceChat.VoiceChatRoomParticipantModel.ProductUserIdString */
#define RR_OFF_VOICE_SPEAKING            0x21u  /* Game.Global.VoiceChat.VoiceChatRoomParticipantModel.IsSpeaking */
#define RR_OFF_SLOTS_DICTIONARY          0x10u  /* Models.Models.BattleCharacterSlots.BattleCharacterSlotsModel._slots */
#define RR_OFF_SLOT_DATA                 0x10u  /* Models.Models.BattleCharacterSlots.BattleCharacterSlotModel._data */
#define RR_OFF_SLOT_DESC                 0x18u  /* Models.Models.BattleCharacterSlots.BattleCharacterSlotModel.Description */
#define RR_OFF_SLOT_NICKNAME             0x20u  /* Models.Models.BattleCharacterSlots.BattleCharacterSlotModel.Nickname (raw string) */
#define RR_OFF_SLOT_ENTITY_ID            0x20u  /* Models.Data.BattleCharacterSlotData.EntityId */
#define RR_OFF_SLOT_PUBLIC_ID            0x28u  /* Models.Data.BattleCharacterSlotData.PublicId */
#define RR_OFF_SLOT_CLAN_TAG             0x30u  /* Models.Data.BattleCharacterSlotData.ClanTag */
#define RR_OFF_SLOT_USER_ID              0x38u  /* Models.Data.BattleCharacterSlotData.EOSProductUserId */
#define RR_OFF_SEATS_DATA                0x10u  /* Models.Models.VehicleSeats.VehicleSeatsModel._data */
#define RR_OFF_SEAT_OCCUPIED             0x20u  /* Models.Data.Vehicle.VehicleSeatData.Occupied */
#define RR_OFF_SEAT_ENTITY_ID            0x28u  /* Models.Data.Vehicle.VehicleSeatData.EntityId */
#define RR_OFF_CAR_ID                    0x10u  /* Models.Models.Car.CarModel.Id */
#define RR_OFF_CAR_OWNER_ROLE            0x48u  /* Models.Models.Car.CarModel.OwnerRole */
#define RR_OFF_CAR_DESC                  0x78u  /* Models.Models.Car.CarModel.Description */
#define RR_OFF_CAR_TRANSFORM             0xC0u  /* Models.Models.Car.CarModel.Transform */
#define RR_OFF_CAR_SEATS                 0xE0u  /* Models.Models.Car.CarModel.Seats */
#define RR_OFF_HELI_ID                   0x10u  /* Models.Models.Helicopter.HelicopterModel.Id */
#define RR_OFF_HELI_OWNER_ROLE           0xE8u  /* Models.Models.Helicopter.HelicopterModel.OwnerRole */
#define RR_OFF_HELI_DESC                 0x48u  /* Models.Models.Helicopter.HelicopterModel.Description */
#define RR_OFF_HELI_TRANSFORM            0x70u  /* Models.Models.Helicopter.HelicopterModel.Transform */
#define RR_OFF_HELI_SEATS                0x90u  /* Models.Models.Helicopter.HelicopterModel.Seats */
#define RR_OFF_ENTRY_GAME                0x28u  /* Start.UnityEntry._game */
#define RR_OFF_GAME_MODEL                RR_BUILD_GAME_MODEL /* Game.GameModel on Game */
#define RR_OFF_GAME_BATTLE               0x10u  /* Game.GameModel._battleModel */
#define RR_OFF_BATTLE_ENTITIES           0x90u  /* Game.Battle.BattleModel.BattleEntitiesModel */
#define RR_OFF_BATTLE_CAMERA             0x358u  /* Game.Battle.BattleModel.BattleCameraModel */
#define RR_OFF_BATTLE_AIM                0x198u  /* Game.Battle.BattleModel.AimTargetModel */
#define RR_OFF_BATTLE_ROTATION           0x40u   /* Game.Battle.BattleModel.PlayerRotationInput */
#define RR_OFF_BATTLE_INPUT              0x50u   /* Game.Battle.BattleModel.BattleInputModel */
#define RR_OFF_BATTLE_SHOT_INTENTION     0x1F0u  /* Game.Battle.BattleModel.ShotIntentionModel */
#define RR_OFF_BATTLE_SHOT_PARAMS_AUTO   0x1F8u  /* Game.Battle.BattleModel.AutomaticShotParamsModel */
#define RR_OFF_BATTLE_SHOT_PARAMS_SINGLE 0x200u  /* Game.Battle.BattleModel.SingleShotParamsModel */
#define RR_OFF_BATTLE_WORLD              0x60u  /* Game.Battle.BattleEntitiesModel._worldEntitiesModel */
#define RR_OFF_BATTLE_MODELS             0x50u  /* Game.Battle.BattleEntitiesModel._models */
#define RR_OFF_BATTLE_SLOTS              0x80u  /* Game.Battle.BattleEntitiesModel._characterSlotModel */
#define RR_OFF_BATTLE_GLOBAL_MODEL       0xB0u  /* Game.Battle.BattleEntitiesModel._globalModel */
#define RR_OFF_GLOBAL_PARTY_MODEL        0xC8u  /* Game.Global.GlobalModel.PartyModel */
#define RR_OFF_PARTY_MEMBERS             0x38u  /* Game.Global.PartyModel._actualPartyMemberModels */
#define RR_OFF_PARTY_HAS_PARTY           0x60u  /* Game.Global.PartyModel.HasParty */
#define RR_OFF_VIEWS_BATTLE              0x18u  /* Game.Battle.BattleEntitiesUpdater._battleEntitiesModel */
#define RR_OFF_VIEWS_MODEL               0x70u  /* Game.Battle.BattleEntitiesUpdater._battleModel */
#define RR_OFF_VIEWS_CHARACTERS          0x110u  /* Game.Battle.BattleEntitiesUpdater._characterEntityViews */
#define RR_OFF_VIEWS_CARS                0x118u  /* Game.Battle.BattleEntitiesUpdater._carEntityViews */
#define RR_OFF_VIEWS_HELICOPTERS         0x120u  /* Game.Battle.BattleEntitiesUpdater._helicopterEntityViews */
#define RR_OFF_AIM_BATTLE                0x30u  /* Game.Battle.Entities.Player.Updaters.BattleAimTargetUpdater._battleEntitiesModel */
#define RR_OFF_AIM_BRAIN                 0x48u  /* Game.Battle.Entities.Player.Updaters.BattleAimTargetUpdater._cinemachineBrain */

#endif /* ROBRUN_SDK_OFFSETS_H */
