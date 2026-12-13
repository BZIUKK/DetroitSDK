# COM instance method tables

Every Lua method name a shipped script can call through `CppCall` is
registered natively by one or more classes. This file is the complete
name-to-handler map, generated from a Ghidra database.

Do not edit by hand. Regenerate with:

```text
analyzeHeadless <proj> DBH -process DetroitBecomeHuman.exe -noanalysis \
    -scriptPath tools/ghidra -postScript ExportMethodTables.java out
py -3 tools/qdlua/script_api.py cicalls --out out/ci_calls.tsv
py -3 tools/ghidra/merge_registrars.py --ci out/ci_calls.tsv \
    --doc docs/com-instance-methods.md
```

`Arity` is the Lua-visible argument count from the static call census and
is a property of the name, not of the class. `Sites` is how many times a
shipped script calls that name. `Handler` is the native function the name
dispatches to in that class; a name registered by several classes has a
different handler in each, and a name registered several times in one
class with different `Types` is a typed overload set with one handler.

## Coverage

| Metric | Value |
|---|---|
| registration functions scanned | **2,268** |
| class/name rows | **6,720** |
| method rows | **3,078** |
| ...distinct method names | **2,444** |
| ...with a native handler | **3,077** |
| distinct handler addresses | **2,736** |
| classes with own methods | **315** |
| registration functions with a class | **320** |
| CI method names called by scripts | **150** |
| ...resolved to a native handler | **129** |
| CI call sites resolved | **25,515 of 25,604** (99.7%) |

## CI method census

The 150 method names the shipped scripts call on a `GetCI` result, the classes that register each name, and how many handlers answer it.

| Method | Sites | Arity | Classes | Handlers |
|---|---:|---:|---|---:|
| `SetActive` | 5862 | 1 | PARTICLE_EMITTER, PARTICLE_COLLIDER, SCRIPT_ZONE, CAMERA_POI_CONTAINER, RETICLE, PREDICT_MOTION_TARGET_CONTAINER, GAME_MANAGER, TRAFFIC_MANAGER, SCRIPT_WIND, OBSTACLE_CORRECTION, ACTION3D_CONTEXT, PLAYER_DEVICE_ABC | 12 |
| `Show` | 3556 | 0 | IHM_PAGE, SCRIPT_ZONE, SCRIPT_ENTITY_ABC, ZONE_SHAPE_ABC, CAMERA_SYSTEM_BANK, <unattributed> | 6 |
| `Hide` | 3220 | 0 | SCRIPT_ZONE, SCRIPT_ENTITY_ABC, ZONE_SHAPE_ABC, CAMERA_SYSTEM_BANK, <unattributed> | 5 |
| `InvokeFXEventNow` | 1666 | 1 | ENTITY_ABC, SCRIPT_ENTITY_ABC, <unattributed> | 3 |
| `SetMotionGraphFloatParameter` | 1320 | 2 | SCRIPT_ENTITY_ABC | 1 |
| `LockMotionGraphFloatParameter` | 1062 | 2 | SCRIPT_ENTITY_ABC | 1 |
| `WatchEntityWithParams` | 1020 | 8 | CHARACTER | 1 |
| `ApplyShaderController` | 1016 | 2 | SCRIPT_ENTITY_ABC, <unattributed> | 2 |
| `Attach` | 827 | 3 | SCRIPT_ENTITY_ABC, CAMERA_DIRECTOR, CAMERA_SYSTEM_BANK | 3 |
| `FadeInMotionGraph` | 478 | 1 | SCRIPT_ENTITY_ABC | 1 |
| `GetName` | 356 | 0 | COMMUNICATOR | 1 |
| `SetLocalOffset` | 296 | 6 | SCRIPT_ENTITY_ABC | 1 |
| `Resume` | 242 | 0 | ENGINE_TEXTURE_VIDEO, SCRIPT_TIMER, WALLCLIMB_GOTO_CONTROLLER, STORYBOARD, VIDEO_PLAYER_CONTROLLER, SCRIPT_DELAY, SEQUENCE_CONTROLLER_PLAY, LEAD_TO_CONTROLLER, <unattributed>, VARIABLE_CONNECTOR_CONTROLLER | 10 |
| `Stop` | 242 | 0 | ENGINE_TEXTURE_VIDEO, DRONE_BEHAVIOR_CONTROLLER, BLEND_CONTROLLER, DYNAMIC_POSITION_CONTROLLER, SEQUENCE_MOVIE_TIME_CONTROLLER, ACTION3D_UI_LINKS_CONTROLLER, SCREEN_SELECTION_CONTROLLER, ROOMBA_CONTROLLER, CHEAT_CODE_CONTROLLER, HIDE_AND_SEEK_CONTROLLER, WALLCLIMB_GP_CONTROLLER, WALLCLIMB_GOTO_CONTROLLER, WALLCLIMB_CRADLE_CONTROLLER, ARRIVAL_ANTICIPATION_CONTROLLER, ANIM_TARGET_CORRECTION_CONTROLLER, SCRIPT_ENTITY_ONSCREEN_CONTROLLER, SIMPLE_DEBUG_MENU, STORYBOARD, TRAFFIC_VEHICLE_EVENT_CONTROLLER, VIDEO_CONTROLLER, SCRIPT_FRAMEWORK_ENTITY_CONTROLLER_ABC, GRAPHIC_OPTIONS_CONTROLLER, GAMEPLAY_GRID_EVENT_CONTROLLER, VIBRATE_CONTROLLER, STAIRS_ZONE_CONTROLLER, ESCALATOR_ZONE_CONTROLLER, ACTION3D_CONTROLLER, SCRIPT_SOUND_CONTROLLER_GET_RTPC, SCRIPT_SOUND_CONTROLLER_POST_EVENT, UI_EVENT_CONTROLLER, RELATIVE_ANIM_CORRECTOR_CONTROLLER, THOUGHT_LIST_CONTROLLER, UI_CONTROLLER, WAIT_STREAMING_CONTROLLER, GAME_FACTORY_REQUEST_CONTROLLER_ABC, ROOT_CONTROLLER, COM_VIDEO_INSTANCE, <unattributed>, COM_INSTANCE_LIST_ITERATOR, VARIABLE_CONNECTOR_CONTROLLER, VARIABLE_CONTROLLER | 41 |
| `Pause` | 233 | 0 | ENGINE_TEXTURE_VIDEO, SCRIPT_TIMER, WALLCLIMB_GOTO_CONTROLLER, STORYBOARD, VIDEO_PLAYER_CONTROLLER, SCRIPT_DELAY, SEQUENCE_CONTROLLER_PLAY, LEAD_TO_CONTROLLER, COM_VIDEO_INSTANCE, <unattributed>, VARIABLE_CONNECTOR_CONTROLLER | 11 |
| `EnableTemporalMovieAnalysis` | 224 | 1 | CHARACTER | 1 |
| `SetTextureStreamingBias` | 222 | 1 | MOTEUR_3D, SCRIPT_ENTITY_ABC | 2 |
| `SetVariableBool` | 204 | 2 | COMMUNICATOR, GC_VARIABLE_CONTAINER, GS_GLOBAL_VARIABLES | 3 |
| `Start` | 200 | 0 | DRONE_BEHAVIOR_CONTROLLER, BLEND_CONTROLLER, DISTANCE_TRACKER_CONTROLLER, DYNAMIC_POSITION_CONTROLLER, CONTROLLER_ENTITY_GOTO_ABC, DRONE_GOTO_PATH_CONTROLLER, CAMERA_CHARACTER_COLLIDER_CONTROLLER, SEQUENCE_MOVIE_TIME_CONTROLLER, ACTION3D_UI_LINKS_CONTROLLER, SCREEN_SELECTION_CONTROLLER, CONTROLLER_ENTITY_FOLLOW, CONTROLLER_FOLLOW_HAND_IN_HAND_PLAYER, SCRIPT_TIMER, ROOMBA_CONTROLLER, CHEAT_CODE_CONTROLLER, HIDE_AND_SEEK_CONTROLLER, WALLCLIMB_GP_CONTROLLER, WALLCLIMB_GOTO_CONTROLLER, WALLCLIMB_CRADLE_CONTROLLER, ARRIVAL_ANTICIPATION_CONTROLLER, ANIM_TARGET_CORRECTION_CONTROLLER, SCRIPT_ENTITY_ONSCREEN_CONTROLLER, SEQUENCE_CONTROLLER_INSTANTIATE, TUS_FRIEND_STATISTICS_CONTROLLER, SIMPLE_DEBUG_MENU, LOCATION_ALERT_CONTROLLER, TRAFFIC_VEHICLE_EVENT_CONTROLLER, WHEELCHAIR_CONTROLLER, VIDEO_CONTROLLER, SCRIPT_DELAY, MENU_CONTROLLER_RUN, VIEWPORT_CONTROLLER_FADE, VIEWPORT_CONTROLLER_FADE_OPACITY, MESSAGE_CONTROLLER, HAND_IN_HAND_CONTROLLER, SCRIPT_ENTITY_CONTROLLER_SEE_ENTITY, ANIM_SOUND_CONTROLLER, RESOURCE_CONTROLLER, SCRIPT_FUNCTION, SCRIPT_FUNCTION_CALL, CAMERA_ZONE_ENTER_MESSAGE_CONTROLLER, SCRIPT_ENTITY_CONTROLLER_DISTANCE, INPUT_DEVICE_CONNECTION_CONTROLLER, GRAPHIC_OPTIONS_CONTROLLER, WARMING_CONTROLLER, CONTROLLER_SYNC, FOOTSTEP_SURFACE_CONTROLLER, SYNCHRONIZE_ENTITY_POSITIONS_CONTROLLER, GAMEPLAY_GRID_EVENT_CONTROLLER, VIBRATE_CONTROLLER, RAISE_EVENT_COUNT_CONTROLLER, RAISE_EVENT_PER_ITEM_CONTROLLER, STAIRS_ZONE_CONTROLLER, ESCALATOR_ZONE_CONTROLLER, IK_BEHAVIOR_TEST_CONTROLLER, WATCH_ENTITY_CONTROLLER, CHARACTER_DIALOG_EVENT_CONTROLLER, IK_QUADRIPED_CONTROLLER, IK_CONSTRAINT_CONTROLLER, LOADING_CONTROLLER, CONTROLLER_ENTITY_ORIENT_TO_TARGET, LOADING_CONTROLLER_FUNCTION, INPUT_CLIENT_LOG_CONTROLLER, LIVE_STREAMING_CONTROLLER, INPUT_CONTROLLER, TUS_LOAD_VUSER_DATA_FROM_SERVER_CONTROLLER, TUS_SAVE_VUSER_DATA_TO_SERVER_CONTROLLER, TUS_LOAD_VUSER_VARIABLES_FROM_SERVER_CONTROLLER, TUS_SAVE_VUSER_VARIABLES_TO_SERVER_CONTROLLER, ACHIEVEMENT_UNLOCK_CONTROLLER, PAINTING_CONTROLLER, NETWORK_USER_CONNECTION_CONTROLLER, NETWORK_CONTROLLER, ACTION3D_CONTROLLER, SCRIPT_SOUND_CONTROLLER_GET_RTPC, UI_EVENT_CONTROLLER, TRAFFIC_SIGNALS_CONTROLLER, RELATIVE_ANIM_CORRECTOR_CONTROLLER, TIMED_ENTITY_VALUE_CONTROLLER, TRAFFIC_PARKING_CONTROLLER, THOUGHT_LIST_CONTROLLER, PLAYER_INPUT_CONTROLLER, UI_CONTROLLER, LOADING_CONTROLLER_CATALOG, ROOT_AIM_CONTROLLER, LOADING_CONTROLLER_CATALOG_GROUP, WAIT_STREAMING_CONTROLLER, TUS_LOAD_USER_DATA_FROM_SERVER_CONTROLLER, TUS_SAVE_USER_DATA_TO_SERVER_CONTROLLER, TUS_LOAD_USER_VARIABLES_FROM_SERVER_CONTROLLER, TUS_SAVE_USER_VARIABLES_TO_SERVER_CONTROLLER, WAIT_IN_LINE_CONTROLLER, GATHERING_CONTROLLER, LEAD_TO_CONTROLLER, MARCH_CONTROLLER, PIGEON_MANAGER, PIGEON_EVENT_CONTROLLER, APPROACH_CONTROLLER, GAME_FACTORY_REQUEST_CONTROLLER_ABC, ROOT_CONTROLLER, <unattributed>, COM_INSTANCE_LIST_ITERATOR, VARIABLE_CONNECTOR_CONTROLLER, VARIABLE_CONTROLLER | 104 |
| `SetShaderControllerValue` | 198 | 2 | CHARACTER | 1 |
| `ForceHighDef` | 178 | 1 | MOTEUR_3D, SCRIPT_ENTITY_ABC | 2 |
| `AddIntersection` | 162 | 3 | TRAFFIC_MANAGER | 1 |
| `SetMotionGraphStateFromTags` | 133 | 1 | SCRIPT_ENTITY_ABC | 1 |
| `InvokeFxEvent` | 131 | 3 | SCRIPT_ENTITY_ABC | 1 |
| `ActivateFootLock` | 118 | 1 | CHARACTER | 1 |
| `ActivateWatchWithParams` | 114 | 5 | CHARACTER | 1 |
| `HasTag` | 112 | 2 | PEDESTRIAN_MANAGER | 1 |
| `AddLocalVariableBool` | 103 | 2 | COMMUNICATOR | 1 |
| `SetWatchTargetWait` | 102 | 2 | CHARACTER | 1 |
| `StopScript` | 102 | 0 | SCRIPT_ZONE, SCRIPT_TIMER, SCRIPT_FUNCTION | 3 |
| `SetWatchSourceWait` | 100 | 3 | CHARACTER | 1 |
| `AddRoadEx` | 91 | 6 | TRAFFIC_MANAGER | 1 |
| `SetVariableFloat` | 90 | 2 | COMMUNICATOR, GC_GUI_2D, GC_GUI_3D, GC_VARIABLE_CONTAINER, GS_GLOBAL_VARIABLES | 5 |
| `SetWatchTargetRaycast` | 83 | 1 | CHARACTER | 1 |
| `GetVariableBool` | 81 | 1 | COMMUNICATOR, GC_VARIABLE_CONTAINER, GS_GLOBAL_VARIABLES | 3 |
| `SaveAttachments` | 73 | 3 | SCRIPT_ENTITY_ABC, GC_ANIMATION_SYSTEM | 2 |
| `EnableMotionKit` | 69 | 1 | SCRIPT_ENTITY_ABC | 1 |
| `LoadAttachments` | 67 | 3 | SCRIPT_ENTITY_ABC, GC_ANIMATION_SYSTEM | 2 |
| `ActivateWatch` | 61 | 1 | CHARACTER | 1 |
| `DetachAll` | 58 | 0 | SCRIPT_ENTITY_ABC | 1 |
| `AddLocalVariableFloat` | 47 | 2 | COMMUNICATOR | 1 |
| `SetRoadVehicleTypeBan` | 47 | 2 | TRAFFIC_MANAGER | 1 |
| `UnsetCatalog` | 47 | 0 | CHARACTER | 1 |
| `SetIntersectionProbability` | 46 | 3 | TRAFFIC_MANAGER | 1 |
| `UnsetGenericMotionKit` | 45 | 0 | SCRIPT_ENTITY_ABC | 1 |
| `SetWatchChestInfluence` | 44 | 2 | CHARACTER | 1 |
| `RetriggerZones` | 40 | 0 | SCRIPT_ENTITY_ABC | 1 |
| `StopWatchAllTargets` | 37 | 0 | CHARACTER | 1 |
| `TeleportToAddressWithAnimPose` | 37 | 6 | SCRIPT_ENTITY_ABC | 1 |
| `SetFromAddressWithOffset` | 36 | 7 | ADDRESS | 1 |
| `EnableMeshStreaming` | 33 | 1 | MOTEUR_3D, SCRIPT_ENTITY_ABC | 2 |
| `GetAddress` | 31 | 0 | SCRIPT_ENTITY_ABC | 1 |
| `ForceFinish` | 26 | 0 | SCRIPT_TIMER | 1 |
| `GetEntity` | 26 | 0 | SCRIPT_ENTITY_ABC | 1 |
| `GetCatalog` | 24 | 0 | SCRIPT_OBJECT, CHARACTER | 2 |
| `RemoveLocalVariable` | 24 | 1 | COMMUNICATOR | 1 |
| `SetNextSmartObjectFilter` | 23 | 2 | PEDESTRIAN_MANAGER | 1 |
| `BindSignalsPedestrianToTraffic` | 21 | 2 | TRAFFIC_MANAGER | 1 |
| `BindSignalsTraffic` | 21 | 2 | TRAFFIC_MANAGER | 1 |
| `GetVariableInt` | 21 | 1 | COMMUNICATOR, GC_VARIABLE_CONTAINER, GS_GLOBAL_VARIABLES | 3 |
| `AddOnScreenDebugOutput` | 20 | 1 | GAME_MANAGER | 1 |
| `AddTags` | 20 | 2 | PEDESTRIAN_MANAGER | 1 |
| `SetVariableInt` | 19 | 2 | COMMUNICATOR, GC_VARIABLE_CONTAINER, GS_GLOBAL_VARIABLES | 3 |
| `SetGMKSpeed` | 18 | 1 | CHARACTER, GMK_CONTEXT | 2 |
| `UnsyncMotionKit` | 17 | 0 | SCRIPT_ENTITY_ABC | 1 |
| `AddLocalVariableInt` | 16 | 2 | COMMUNICATOR | 1 |
| `GetVariableFloat` | 15 | 1 | COMMUNICATOR, GC_GUI_2D, GC_GUI_3D, GC_VARIABLE_CONTAINER, GS_GLOBAL_VARIABLES | 5 |
| `Clear` | 11 | 0 | COM_INSTANCE_LIST, COM_ATTRIBUTE_CONTAINER_ABC, DICTIONARY, PHYSICS_STATE, PHYSICS_SHAPE, PARTICLE_EMITTER, PRIMITIVE_SET, GAMEPLAY_GRID_SETTINGS, DIALOG_CONFIG, MIND_PALACE_SERVICE, CAMERA_POI_CONTAINER, THOUGHT_CONFIG, THOUGHT_LIST_CONFIG, UI_MENU_ENTITY_ANIM_ABC, DIALOG_CONFIG_SERVICE, THOUGHT_SERVICE, USER_ACTION_CONFIG_SERVICE, RETICLE, ACTION3D_BEHAVIOR_CONFIG_ABC_CI, ACTION3D_INPUT_CONFIG_ABC_CI, PREDICT_MOTION_TARGET_CONTAINER, AI_MANAGER, TRAFFIC_MANAGER, MENU, PT_PROP_ARCHETYPE, THOUGHT_TASK_CONFIG, ALIAS_DATABASE, OBSTACLE_CORRECTION, TUS_DATA, ACTION3D_CONFIG, ACTION3D_ACTIVATION_CONFIG, THOUGHT_LIST, PIGEON_MANAGER, <unattributed> | 34 |
| `UnmapHierarchy` | 11 | 0 | SCRIPT_ENTITY_ABC | 1 |
| `BindSignalsPedestrian` | 10 | 2 | TRAFFIC_MANAGER | 1 |
| `Init` | 10 | 0 | CHARACTER, TRAFFIC_MANAGER, OBSTACLE_CORRECTION, UI_MENU_ENTITY, <unattributed> | 5 |
| `SetDiversityR` | 10 | 1 | CHARACTER | 1 |
| `SetIntersectionCurveOffset` | 10 | 5 | TRAFFIC_MANAGER | 1 |
| `SetMaxSpawnPerLane` | 10 | 1 | - | 0 |
| `SetMaxVehicleCount` | 10 | 1 | - | 0 |
| `SetMinimalAnimation` | 10 | 1 | SCRIPT_ENTITY_ABC | 1 |
| `SetVehicleSpawnTimer` | 10 | 1 | - | 0 |
| `Set` | 9 | 7 | ADDRESS, SCRIPT_LOCATOR | 2 |
| `SetTrafficSignalType` | 9 | 2 | TRAFFIC_MANAGER | 1 |
| `TeleportToAddressWithAnimOffset` | 9 | 4 | SCRIPT_ENTITY_ABC | 1 |
| `GetSystemLanguage` | 8 | 0 | GAME_MANAGER | 1 |
| `LoadDynamicChain` | 8 | 1 | SCRIPT_ENTITY_ABC | 1 |
| `SetPdtCrossAllowedDuration` | 8 | 1 | - | 0 |
| `SetPdtCrossClearDuration` | 8 | 1 | - | 0 |
| `SetRoadSpawnPriority` | 8 | 2 | TRAFFIC_MANAGER | 1 |
| `SetSubtitleLanguage` | 8 | 1 | GAME_MANAGER | 1 |
| `AddLane` | 7 | 4 | TRAFFIC_MANAGER | 1 |
| `SetRandSpawnOnInit` | 7 | 1 | - | 0 |
| `AddLocalVariableString` | 6 | 2 | COMMUNICATOR | 1 |
| `GetWorld` | 6 | 0 | GAME_MANAGER | 1 |
| `SetVehicleFullspeedMax` | 6 | 1 | - | 0 |
| `SetVehicleFullspeedMin` | 6 | 1 | - | 0 |
| `SyncMotionKit` | 6 | 2 | SCRIPT_ENTITY_ABC | 1 |
| `EnableDynamicChain` | 4 | 2 | SCRIPT_ENTITY_ABC | 1 |
| `LockFrameRate` | 4 | 1 | GAME_MANAGER | 1 |
| `SetAlias` | 4 | 3 | GAME_MANAGER, CAMERA_SYSTEM_BANK | 2 |
| `SetIhmLanguage` | 4 | 1 | GAME_MANAGER | 1 |
| `UnlockFrameRate` | 4 | 0 | GAME_MANAGER | 1 |
| `WatchAddressWithParams` | 4 | 8 | CHARACTER | 1 |
| `GetDisplay` | 3 | 0 | GAME_MANAGER | 1 |
| `Move` | 3 | 4 | SCRIPT_ENTITY_ABC, ADDRESS, <unattributed> | 3 |
| `SetAudioLanguage` | 3 | 1 | GAME_MANAGER | 1 |
| `SetParkingLaneAutoFillUp` | 3 | 3 | TRAFFIC_MANAGER | 1 |
| `SetParkingLaneParkStyle` | 3 | 3 | TRAFFIC_MANAGER | 1 |
| `SetParkingSpaceSize` | 3 | 3 | TRAFFIC_MANAGER | 1 |
| `SetPlayableCharacterNavigationOnRoads` | 3 | 1 | - | 0 |
| `SetPosition` | 3 | 3 | SCRIPT_ENTITY_ABC, ADDRESS, <unattributed> | 3 |
| `SetVehicleCountAroundPlayerAngle` | 3 | 1 | - | 0 |
| `SetVehicleCountAroundPlayerDistance` | 3 | 1 | - | 0 |
| `SetVehicleInterruptionDistanceThreshold` | 3 | 1 | - | 0 |
| `SetVehicleInterruptionSpeedThreshold` | 3 | 1 | - | 0 |
| `ActivateWatchEx` | 2 | 2 | CHARACTER | 1 |
| `AddParkingLane` | 2 | 5 | TRAFFIC_MANAGER | 1 |
| `GetGlobalPosition` | 2 | 0 | ENTITY_ABC, SCRIPT_ENTITY_ABC | 2 |
| `HidePedestrians` | 2 | 0 | PEDESTRIAN_MANAGER | 1 |
| `ResumeGame` | 2 | 0 | GAME_MANAGER | 1 |
| `SetFromOffsetFromAddress` | 2 | 7 | ADDRESS | 1 |
| `SetHead` | 2 | 1 | ADDRESS | 1 |
| `SetOrientation` | 2 | 3 | SCRIPT_ENTITY_ABC, ADDRESS | 2 |
| `SetParkingSpaceSideBlocked` | 2 | 4 | TRAFFIC_MANAGER | 1 |
| `SetParkingSpaceTypeRestriction` | 2 | 3 | TRAFFIC_MANAGER | 1 |
| `SetVehicleDefaultWarningCooldown` | 2 | 1 | - | 0 |
| `AddBusParkingLane` | 1 | 5 | TRAFFIC_MANAGER | 1 |
| `CleanInterscene` | 1 | 0 | GAME_MANAGER, <unattributed> | 2 |
| `DeleteDynamicChain` | 1 | 1 | SCRIPT_ENTITY_ABC | 1 |
| `GetHead` | 1 | 0 | ADDRESS | 1 |
| `GetPositionX` | 1 | 0 | ADDRESS, CAMERA_BEHAVIOR_ABC | 2 |
| `GetPositionY` | 1 | 0 | ADDRESS, CAMERA_BEHAVIOR_ABC | 2 |
| `GetPositionZ` | 1 | 0 | ADDRESS, CAMERA_BEHAVIOR_ABC | 2 |
| `GetShapeDirection` | 1 | 2 | SCRIPT_ZONE | 1 |
| `GetVariableString` | 1 | 1 | COMMUNICATOR, GC_GUI_2D, GC_GUI_3D, GC_VARIABLE_CONTAINER, GS_GLOBAL_VARIABLES | 5 |
| `HasVariable` | 1 | 1 | COMMUNICATOR, GC_VARIABLE_CONTAINER, GS_GLOBAL_VARIABLES | 3 |
| `Kill` | 1 | 0 | SCRIPT_EVENT_CONTROLLER | 1 |
| `MoveY` | 1 | 2 | SCRIPT_ENTITY_ABC, ADDRESS, <unattributed> | 3 |
| `MoveZ` | 1 | 2 | SCRIPT_ENTITY_ABC, ADDRESS, <unattributed> | 3 |
| `PauseGame` | 1 | 0 | GAME_MANAGER | 1 |
| `SetGMKContext` | 1 | 1 | CHARACTER | 1 |
| `SetHierarchyLodDistanceFactor` | 1 | 1 | SCRIPT_ENTITY_ABC | 1 |
| `SetLodBias` | 1 | 1 | SCRIPT_ENTITY_ABC | 1 |
| `SetLodDistanceFactor` | 1 | 1 | CHARACTER | 1 |
| `SetParkingLaneBlendToCenter` | 1 | 3 | TRAFFIC_MANAGER | 1 |
| `SetPlayableCharacterClearPathOnCrosswalks` | 1 | 1 | - | 0 |
| `SetSpeedVariableInertia` | 1 | 1 | - | 0 |
| `SetTriggerLoadigns` | 1 | 1 | SCRIPT_ENTITY_ABC | 1 |
| `SetVehicleInterruptionEventGlobalCooldown` | 1 | 1 | - | 0 |
| `SetVehicleStuckDistanceThreshold` | 1 | 1 | - | 0 |
| `SetVehicleStuckEventGlobalCooldown` | 1 | 1 | - | 0 |
| `SetVehicleStuckSpeedThreshold` | 1 | 1 | - | 0 |
| `SetVehicleStuckWarningDelay` | 1 | 1 | - | 0 |
| `SetZoneType` | 1 | 1 | SCRIPT_ZONE | 1 |

`-` in `Classes` is one of the 21 names that no scanned registration function declares. They are all traffic-manager setters whose name strings are absent from the retail executable, so the scripts either call them on a Lua-side wrapper or those sites never reach a native method table.

## Class tables

Classes ordered by how many methods they register themselves; inherited methods appear under the class that registers them, so a derived class lists only its own additions.

### <unattributed> (no class id, registrar `0x140C6DC40`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Aborted` | method |  |  | `0x140C462A0` |  |
| `Activate` | method |  |  | `0x14045A190` |  |
| `ActivateChildren` | method |  |  | `0x14045A1A0` | 0x10 |
| `ActivateDevices` | method |  |  | `0x1407E6F70` |  |
| `ActivateFootlock` | method |  |  | `0x1404352B0` |  |
| `ActivateObject` | method |  |  | `0x14045D5E0;0x140498AB0` |  |
| `ActivateObjectMappings` | method |  |  | `0x1407E6E60` |  |
| `ActivateOneSubtitle` | method |  |  | `0x140794C40` |  |
| `ActivateSubtitle` | method |  |  | `0x140794C00` |  |
| `AdaptActionControlsSensorGeneric` | method |  |  | `0x1407A6880` |  |
| `AdaptActionControlsSensorPC` | method |  |  | `0x1407A68A0` |  |
| `AdaptActionControlsSensorPS4` | method |  |  | `0x1407A6860` |  |
| `AdaptActionControlsTouchGeneric` | method |  |  | `0x1407A68E0` |  |
| `AdaptActionControlsTouchPC` | method |  |  | `0x1407A6900` |  |
| `AdaptActionControlsTouchPS4` | method |  |  | `0x1407A68C0` |  |
| `Add` | method |  |  | `0x1405A06A0` |  |
| `AddGlobalVariableBool` | method |  |  | `0x14045D780` |  |
| `AddGlobalVariableComInstance` | method |  |  | `0x14045D8F0` |  |
| `AddGlobalVariableFloat` | method |  |  | `0x14045D860` |  |
| `AddGlobalVariableGameObject` | method |  |  | `0x14045D900` |  |
| `AddGlobalVariableInt` | method |  |  | `0x14045D7F0` |  |
| `AddGlobalVariableString` | method |  |  | `0x14045D8E0` |  |
| `AddGlobalVariableVector4` | method |  |  | `0x14045D910` |  |
| `AddInteractor` | method |  |  | `0x140C1E580` |  |
| `AddRootObject` | method |  |  | `0x1404484E0` |  |
| `AddToSceneGraph` | method |  |  | `0x1408BD190` |  |
| `AllowFootlockOnMokitStart` | method |  |  | `0x140435310` |  |
| `AllowFootlockOnMokitStop` | method |  |  | `0x140435340` |  |
| `AllowIkActionOutsideMokit` | method |  |  | `0x140435370` |  |
| `Analyze` | method |  |  | `0x140A18310` | 0x7 |
| `ApplyShaderController` | method | 2 | 1016 | `0x1402E5000;0x14088F410` |  |
| `AreGraphicOptionsAboveRecommended` | method |  |  | `0x1402EAF20` |  |
| `AttachCharacter` | method |  |  | `0x140CD1440` |  |
| `AttachTo` | method |  |  | `0x1402E28A0` |  |
| `AutoDetectGraphicOptions` | method |  |  | `0x1402EAF30` |  |
| `Bending` | method |  |  | `0x140A18340` | 0x7 |
| `CancelCurrentAction` | method |  |  | `0x140C459F0` |  |
| `CancelStaticDatabaseRestore` | method |  |  | `0x1404443F0` |  |
| `CatalogForceHighDef` | method |  |  | `0x140A65B60` | 0xb |
| `CatalogForceLowDef` | method |  |  | `0x140A65DA0` | 0xb |
| `CleanInterscene` | method | 0 | 1 | `0x14083E3E0;0x140C4A880` |  |
| `Clear` | method | 0 | 11 | `0x1405A0760` |  |
| `ClearMenuPool` | method |  |  | `0x140794DF0` |  |
| `ClearObjectMapping` | method |  |  | `0x14045D6A0;0x140498B30;0x1407E6E20` |  |
| `ClearObjectMappings` | method |  |  | `0x14045D6B0;0x1407E6E00` |  |
| `ClearRootObjects` | method |  |  | `0x1404484D0` |  |
| `ClearSubtitleOffsetModeOverride` | method |  |  | `0x140794DD0` |  |
| `Completed` | method |  |  | `0x140C46260` | 0x9 |
| `Copy` | method |  |  |  |  |
| `CreateObjectInstance` | method |  |  | `0x14045D610;0x140498AD0` |  |
| `CreateObjectInstanceEx` | method |  |  | `0x14045D620;0x140498AE0` |  |
| `Deactivate` | method |  |  | `0x14045A210` |  |
| `DeactivateChildren` | method |  |  | `0x14045A220` |  |
| `DeactivateDevices` | method |  |  | `0x1407E6FD0` |  |
| `DeactivateObject` | method |  |  | `0x14045D5F0;0x140498AC0` |  |
| `DeactivateObjectMappings` | method |  |  | `0x1407E6E90` |  |
| `DeactivateOneSubtitle` | method |  |  | `0x140794C80` |  |
| `DeactivateSubtitle` | method |  |  | `0x140794C20` |  |
| `DestroyAllObjects` | method |  |  | `0x14045D640` |  |
| `DestroyObject` | method |  |  | `0x14045D630;0x140498AF0` |  |
| `Detach` | method |  |  | `0x1402E28B0` |  |
| `DetachCharacter` | method |  |  | `0x140CD1450` |  |
| `DialogSetInversedY` | method |  |  | `0x1407A6EF0` |  |
| `DialogSetReassignInputs` | method |  |  | `0x1407A6F00` |  |
| `DisableAllSmartObjects` | method |  |  | `0x140CD1470` |  |
| `DisableSmartObject` | method |  |  | `0x140CD14F0` |  |
| `DispatchMessage` | method |  |  | `0x1404467D0` |  |
| `DumpBenchmarkResults` | method |  |  | `0x1402EAF70` |  |
| `Enable` | method |  |  | `0x1404443A0;0x1408369A0;0x140837DE0;0x14083EC10` |  |
| `EnableCutsceneCheck` | method |  |  | `0x1404443D0` |  |
| `EnableKeyboardMouseMode` | method |  |  | `0x1407A6C90` |  |
| `EnableSmartObject` | method |  |  | `0x140CD1500` |  |
| `Evaluate` | method |  |  | `0x1404AE940` |  |
| `EvaluateAngle3D` | method |  |  | `0x1404AE990` |  |
| `EvaluateBool` | method |  |  | `0x1404AE950` |  |
| `EvaluateColor` | method |  |  | `0x1404AE9D0` |  |
| `EvaluateColorFloat` | method |  |  | `0x1404AE9E0` |  |
| `EvaluateComInstance` | method |  |  | `0x1404AE9F0` |  |
| `EvaluateFloat` | method |  |  | `0x1404AE970` |  |
| `EvaluateGameObject` | method |  |  | `0x1404AEA00` |  |
| `EvaluateInt` | method |  |  | `0x1404AE960` |  |
| `EvaluateQuaternion` | method |  |  | `0x1404AE9C0` |  |
| `EvaluateString` | method |  |  | `0x1404AE980` |  |
| `EvaluateVector2` | method |  |  | `0x1404AE9A0` |  |
| `EvaluateVector4` | method |  |  | `0x1404AE9B0` |  |
| `FirstScriptEventOverride` | method |  |  | `0x1404AD2A0` |  |
| `Flush` | method |  |  | `0x140869A70` |  |
| `ForceAdaptActionControls` | method |  |  | `0x1407A6920` |  |
| `GenericGetAngle3D` | method |  |  | `0x14055C020` | 0xe;0x12 |
| `GenericGetBool` | method |  |  | `0x14055C020` |  |
| `GenericGetCI` | method |  |  | `0x14055C020` | 0xe;0x1 |
| `GenericGetChar` | method |  |  | `0x14055C020` | 0xe;0xc |
| `GenericGetColor` | method |  |  | `0x14055C020` | 0xe;0x13 |
| `GenericGetColorFloat` | method |  |  | `0x14055C020` | 0xe;0x14 |
| `GenericGetFloat` | method |  |  | `0x14055C020` |  |
| `GenericGetGameObject3dTarget` | method |  |  | `0x14055C020` | 0xe;0x40 |
| `GenericGetGameObjectVariable` | method |  |  | `0x14055C020` | 0xe;0x42 |
| `GenericGetInt` | method |  |  | `0x14055C020` |  |
| `GenericGetListContainer` | method |  |  | `0x14055C020` | 0xe;0x28 |
| `GenericGetPoint2D` | method |  |  | `0x14055C020` | 0xe;0x15 |
| `GenericGetQpf` | method |  |  | `0x14055C020` | 0xe;0x29 |
| `GenericGetQuaternion` | method |  |  | `0x14055C020` | 0xe;0x17 |
| `GenericGetScriptableObject` | method |  |  | `0x14055C020` | 0xe;0x3b |
| `GenericGetShort` | method |  |  | `0x14055C020` | 0xe;0xf |
| `GenericGetString` | method |  |  | `0x14055C020` | 0xe;0x10 |
| `GenericGetVector` | method |  |  | `0x14055C020` | 0xe;0x19 |
| `GenericGetVectorContainer` | method |  |  | `0x14055C020` | 0xe;0x27 |
| `GenericSetAngle3D` | method |  |  | `0x14055C800` | 0xe;0x12 |
| `GenericSetBool` | method |  |  | `0x14055C800` |  |
| `GenericSetCI` | method |  |  | `0x14055C800` |  |
| `GenericSetChar` | method |  |  | `0x14055C800` | 0xe;0xc |
| `GenericSetColor` | method |  |  | `0x14055C800` | 0xe;0x13 |
| `GenericSetColorFloat` | method |  |  | `0x14055C800` | 0xe;0x14 |
| `GenericSetDListContainer` | method |  |  | `0x14055C800` | 0xe;0x28 |
| `GenericSetFloat` | method |  |  | `0x14055C800` |  |
| `GenericSetGameObject3dTarget` | method |  |  | `0x14055C800` | 0xe;0x40 |
| `GenericSetGameObjectVariable` | method |  |  | `0x14055C800` | 0xe;0x42 |
| `GenericSetInt` | method |  |  | `0x14055C800` |  |
| `GenericSetPoint2D` | method |  |  | `0x14055C800` | 0xe;0x15 |
| `GenericSetQpf` | method |  |  | `0x14055C800` | 0xe;0x29 |
| `GenericSetQuaternion` | method |  |  | `0x14055C800` | 0xe;0x17 |
| `GenericSetScriptableObject` | method |  |  | `0x14055C800` | 0xe;0x3b |
| `GenericSetShort` | method |  |  | `0x14055C800` | 0xe;0xf |
| `GenericSetString` | method |  |  | `0x14055C800` | 0xe;0x10 |
| `GenericSetVector` | method |  |  | `0x14055C800` | 0xe;0x19 |
| `GenericSetVectorContainer` | method |  |  | `0x14055C800` | 0xe;0x27 |
| `GetAllDisplayResolutionsString` | method |  |  | `0x1402EB2C0` |  |
| `GetAmbientOcclusion` | method |  |  | `0x1402EBBF0` |  |
| `GetAttributeBool` | method |  |  | `0x14045A360` |  |
| `GetAttributeComInstance` | method |  |  | `0x14045A420` |  |
| `GetAttributeFloat` | method |  |  | `0x14045A3A0` |  |
| `GetAttributeGameObject` | method |  |  | `0x14045A440` |  |
| `GetAttributeInt` | method |  |  | `0x14045A380` |  |
| `GetAttributeString` | method |  |  | `0x14045A3C0` |  |
| `GetAttributeVector` | method |  |  | `0x14045A400` |  |
| `GetAttributeVector2` | method |  |  | `0x14045A3E0` |  |
| `GetBloom` | method |  |  | `0x1402EBC70` |  |
| `GetBrightness` | method |  |  | `0x1402EB4B0` |  |
| `GetCASSharpen` | method |  |  | `0x1402EB5A0` |  |
| `GetCI` | method |  |  | `0x14045A4B0` |  |
| `GetCurrentScriptEventOverrideFunction` | method |  |  | `0x1404AD360` |  |
| `GetCurrentScriptEventOverrideObjectContext` | method |  |  | `0x1404AD3C0` |  |
| `GetCurrentScriptEventOverrideObjectId` | method |  |  | `0x1404AD3B0` |  |
| `GetDepthOfField` | method |  |  | `0x1402EBB60` |  |
| `GetDesktopResolutionHeight` | method |  |  | `0x1402EB210` |  |
| `GetDesktopResolutionWidth` | method |  |  | `0x1402EB1B0` |  |
| `GetDisplayMode` | method |  |  | `0x1402EB080` |  |
| `GetDisplayQuality` | method |  |  | `0x1402EB620` |  |
| `GetDisplayResolution` | method |  |  | `0x1402EB0E0` |  |
| `GetDisplayResolutionCount` | method |  |  | `0x1402EB270` |  |
| `GetDisplayResolutionHeight` | method |  |  | `0x1402EB150` |  |
| `GetDisplayResolutionHeightIndex` | method |  |  | `0x1402EB1A0` |  |
| `GetDisplayResolutionWidth` | method |  |  | `0x1402EB0F0` |  |
| `GetDisplayResolutionWidthIndex` | method |  |  | `0x1402EB140` |  |
| `GetFXVariable` | method |  |  | `0x140A67F40` | 0x10;0xd |
| `GetFrameRateLimit` | method |  |  | `0x1402EB3B0` |  |
| `GetGameDeltaTime` | method |  |  | `0x14045DD90` |  |
| `GetGlobalVariableBool` | method |  |  | `0x14045DA10` |  |
| `GetGlobalVariableComInstance` | method |  |  | `0x14045DB50` |  |
| `GetGlobalVariableFloat` | method |  |  | `0x14045DAE0` |  |
| `GetGlobalVariableGameObject` | method |  |  | `0x14045DB60` |  |
| `GetGlobalVariableInt` | method |  |  | `0x14045DA70` |  |
| `GetGlobalVariableString` | method |  |  | `0x14045DB40` |  |
| `GetGlobalVariableVector4` | method |  |  | `0x14045DB70` |  |
| `GetHDR` | method |  |  | `0x1402EB530` |  |
| `GetInstallSpeed` | method |  |  | `0x1407EDD30` |  |
| `GetLabel` | method |  |  | `0x14045A310` |  |
| `GetLoadCatalogGraph` | method |  |  | `0x140A66190` | 0xb |
| `GetModelQuality` | method |  |  | `0x1402EB860` |  |
| `GetMonitor` | method |  |  | `0x1402EAFB0` |  |
| `GetMonitorCount` | method |  |  | `0x1402EAFF0` |  |
| `GetMotionBlurQuality` | method |  |  | `0x1402EB8F0` |  |
| `GetMparCount` | method |  |  | `0x1407A7960` |  |
| `GetObjectFromComInstance` | method |  |  | `0x14045D6D0` |  |
| `GetObjectID` | method |  |  | `0x1407E6EB0` |  |
| `GetObjectLabel` | method |  |  | `0x1407E6EA0` |  |
| `GetObjectString` | method |  |  | `0x1407E6F00` |  |
| `GetObjectToTest` | method |  |  | `0x14045D6F0` |  |
| `GetParCount` | method |  |  | `0x1407A7990` |  |
| `GetParticleQuality` | method |  |  | `0x1402EBA60` |  |
| `GetPendingChunkProgress` | method |  |  | `0x1407EDD60` |  |
| `GetPlayerEntity` | method |  |  | `0x1407A6740` |  |
| `GetPrefetchOnLoadingScreen` | method |  |  | `0x140A66CB0` | 0xb |
| `GetResolutionScaling` | method |  |  | `0x1402EB360` |  |
| `GetRootController` | method |  |  | `0x1404471A0` | 0x11 |
| `GetRuntimeId` | method |  |  | `0x14045A340` |  |
| `GetScreenSpaceReflection` | method |  |  | `0x1402EBA10` |  |
| `GetShadowQuality` | method |  |  | `0x1402EB7D0` |  |
| `GetSubSurfaceScattering` | method |  |  | `0x1402EBAE0` |  |
| `GetTextureFiltering` | method |  |  | `0x1402EB740` |  |
| `GetTextureQuality` | method |  |  | `0x1402EB6B0` |  |
| `GetVSync` | method |  |  | `0x1402EB440` |  |
| `GetVolumetricLighting` | method |  |  | `0x1402EB980` |  |
| `HasGlobalVariable` | method |  |  | `0x14045D9D0` |  |
| `Hide` | method | 0 | 3220 | `0x14094B760` |  |
| `HideCatalog` | method |  |  | `0x140A64F50` |  |
| `Init` | method | 0 | 10 | `0x140A652D0` | 0x4 |
| `Initialize` | method |  |  | `0x1408699D0;0x14086A090;0x14086A260` |  |
| `InstantiateObjectPack` | method |  |  | `0x1404AD290` |  |
| `InvokeFXEvent` | method |  |  | `0x1402E4EB0;0x140A68430` | 0xd;0x10 |
| `InvokeFXEventAt` | method |  |  | `0x1402E4F40;0x140A68710` | 0x10;0xd;0x19 |
| `InvokeFXEventInterpolate` | method |  |  | `0x1402E4F50;0x140A68A60` | 0x10;0xd;0x19 |
| `InvokeFXEventNow` | method | 1 | 1666 | `0x1402E4EC0;0x140A681B0` | 0x10 |
| `IsChunkOnHDD` | method |  |  | `0x1407EDD90` |  |
| `IsObjectActivated` | method |  |  | `0x14045D600` |  |
| `IsObjectRegistered` | method |  |  | `0x14045D680` |  |
| `KillCurrentAction` | method |  |  | `0x140C45A00` |  |
| `LaunchBrain` | method |  |  | `0x140C459A0` |  |
| `LoadCatalogGraph` | method |  |  | `0x140A65820` |  |
| `LockMaterial` | method |  |  | `0x140A493C0` |  |
| `LogBool` | method |  |  | `0x140A18170` |  |
| `LogBoolEx` | method |  |  | `0x140A181B0` |  |
| `LogFloat` | method |  |  | `0x140A18160` |  |
| `LogFloatEx` | method |  |  | `0x140A181A0` |  |
| `LogInt` | method |  |  | `0x140A18150` |  |
| `LogIntEx` | method |  |  | `0x140A18190` |  |
| `LogString` | method |  |  | `0x140A18180` |  |
| `LogStringEx` | method |  |  | `0x140A181C0` |  |
| `LookAt` | method |  |  | `0x140A73EA0` |  |
| `MindPalaceEnd` | method |  |  | `0x140A182D0` | 0xd |
| `MindPalaceStart` | method |  |  | `0x140A182B0` | 0xf |
| `Move` | method | 4 | 3 | `0x1402E2500` | 0x4 |
| `MoveX` | method |  |  | `0x1402E2560` |  |
| `MoveY` | method | 2 | 1 | `0x1402E25B0` |  |
| `MoveZ` | method | 2 | 1 | `0x1402E2600` |  |
| `MuteFx` | method |  |  | `0x140A49350` |  |
| `MuteSound` | method |  |  | `0x140A492F0` |  |
| `Next` | method |  |  | `0x1405A0780` |  |
| `NextScriptEventOverride` | method |  |  | `0x1404AD2F0` |  |
| `Output` | method |  |  | `0x1404AEA10` |  |
| `OverrideSubtitleOffsetMode` | method |  |  | `0x140794DC0` |  |
| `OverwriteDefault` | method |  |  | `0x1404349B0` |  |
| `Pause` | method | 0 | 233 | `0x1404B30B0;0x140A73F30` |  |
| `PauseBrain` | method |  |  | `0x140C459D0` |  |
| `PauseEnd` | method |  |  | `0x140A18290` |  |
| `PauseStart` | method |  |  | `0x140A18270` |  |
| `PostComSoundEvent` | method |  |  | `0x1409F5630` |  |
| `Preconstruct` | method |  |  | `0x140A18330` | 0xc |
| `Preload` | method |  |  | `0x140A654A0` | 0x7 |
| `PreloadAndShowGraphics` | method |  |  | `0x140A66810` |  |
| `PreloadBase` | method |  |  | `0x140A662F0` |  |
| `PreloadGraphics` | method |  |  | `0x140A66670` |  |
| `ProcessScriptEvent` | method |  |  | `0x1404AD3D0` |  |
| `PushReplayLog` | method |  |  | `0x140A69890` |  |
| `RaiseError` | method |  |  | `0x140139FF0` |  |
| `ReadFromFile` | method |  |  | `0x1402EAEC0` |  |
| `RebuildRegions` | method |  |  | `0x140CD25E0` |  |
| `Reconstruct` | method |  |  | `0x140A18320` | 0xb |
| `Register` | method |  |  | `0x14045A110` |  |
| `RegisterActiveUser` | method |  |  | `0x14086A270` |  |
| `RegisterChildren` | method |  |  | `0x14045A120` |  |
| `RegisterObject` | method |  |  | `0x14045D660;0x140498B00` |  |
| `RegisterObjectMapping` | method |  |  | `0x1407E6DF0` |  |
| `RegisterScriptEventOverride` | method |  |  | `0x14045D750` |  |
| `RegisterVariableAsRTPC` | method |  |  | `0x1409F5660` |  |
| `Remove` | method |  |  | `0x1405A0720` |  |
| `RemoveFromSceneGraph` | method |  |  | `0x1408BD1E0` |  |
| `RemoveGlobalVariable` | method |  |  | `0x14045D980` |  |
| `ResendEntryEvents` | method |  |  | `0x140953DB0` |  |
| `Reset` | method |  |  | `0x140940910` | 0x5 |
| `ResetDomainCeilings` | method |  |  | `0x140139FF0` |  |
| `Resume` | method | 0 | 242 | `0x1404B30B0;0x140A73F90` |  |
| `ResumeReplay` | method |  |  | `0x140139FF0` |  |
| `RotateX` | method |  |  | `0x1402E26A0` |  |
| `RotateY` | method |  |  | `0x1402E26E0` |  |
| `RotateYXZ` | method |  |  | `0x1402E2650` |  |
| `RotateZ` | method |  |  | `0x1402E2720` |  |
| `Scale` | method |  |  | `0x1402E27A0` | 0x5 |
| `ScaleX` | method |  |  | `0x1402E27E0` | 0x6 |
| `ScaleY` | method |  |  | `0x1402E2820` | 0x6 |
| `ScaleZ` | method |  |  | `0x1402E2860` | 0x6 |
| `SceneEnd` | method |  |  | `0x140A181F0` |  |
| `SceneStart` | method |  |  | `0x140A181D0` |  |
| `ScriptToggleHeatmap` | method |  |  | `0x14083E400` |  |
| `SequenceResult` | method |  |  | `0x140A18300` | 0xe |
| `SetActionMouseHoldButtonType` | method |  |  | `0x1407A6950` |  |
| `SetActionMouseSensitivity` | method |  |  | `0x1407A6930` |  |
| `SetActionUnlockInput` | method |  |  | `0x1407A6980` |  |
| `SetActivateObjectMappingsDeferred` | method |  |  | `0x1407E6F60` |  |
| `SetAdaptActionControls` | method |  |  | `0x1407A6830` |  |
| `SetAllMeshLodDistanceFactor` | method |  |  | `0x140A68F00` | 0xd |
| `SetAmbientOcclusion` | method |  |  | `0x1402EBBB0` |  |
| `SetAttributeBool` | method |  |  | `0x14045A350` |  |
| `SetAttributeComInstance` | method |  |  | `0x14045A410` |  |
| `SetAttributeFloat` | method |  |  | `0x14045A390` |  |
| `SetAttributeGameObject` | method |  |  | `0x14045A430` |  |
| `SetAttributeInt` | method |  |  | `0x14045A370` |  |
| `SetAttributeString` | method |  |  | `0x14045A3B0` |  |
| `SetAttributeVector` | method |  |  | `0x14045A3F0` |  |
| `SetAttributeVector2` | method |  |  | `0x14045A3D0` |  |
| `SetBackupOnSuccess` | method |  |  | `0x140448570` |  |
| `SetBloom` | method |  |  | `0x1402EBC30` |  |
| `SetBrightness` | method |  |  | `0x1402EB480` |  |
| `SetCASSharpen` | method |  |  | `0x1402EB570` |  |
| `SetCI` | method |  |  | `0x14045A4C0` |  |
| `SetCameraGallerySmoothDurationPan` | method |  |  | `0x1407A6EC0` |  |
| `SetCameraGallerySmoothDurationZoom` | method |  |  | `0x1407A6EE0` |  |
| `SetCameraGallerySpeedZoom` | method |  |  | `0x1407A6ED0` |  |
| `SetCameraInertia360` | method |  |  | `0x1407A6E00` |  |
| `SetCameraInertiaIco` | method |  |  | `0x1407A6E30` |  |
| `SetCameraMouseSensibilityX` | method |  |  | `0x1407A6CB0` |  |
| `SetCameraMouseSensibilityY` | method |  |  | `0x1407A6CE0` |  |
| `SetCameraMouseSmoothTimeFactor` | method |  |  | `0x1407A6D10` |  |
| `SetCameraRelativeModeIco` | method |  |  | `0x1407A6E60` |  |
| `SetCameraRelativeSpeedIco` | method |  |  | `0x1407A6E80` |  |
| `SetCameraRemoveRollIco` | method |  |  | `0x1407A6E40` |  |
| `SetCameraSpeedX360` | method |  |  | `0x1407A6E10` |  |
| `SetCameraSpeedY360` | method |  |  | `0x1407A6E20` |  |
| `SetCameraSphereSmoothDuration` | method |  |  | `0x1407A6EB0` |  |
| `SetCameraSphereSpeedHead` | method |  |  | `0x1407A6E90` |  |
| `SetCameraSphereSpeedPitch` | method |  |  | `0x1407A6EA0` |  |
| `SetCameraSwitchAlternativeInput` | method |  |  | `0x1407A6D90` |  |
| `SetCameraSwitchInput` | method |  |  | `0x1407A6D20` |  |
| `SetCatalog` | method |  |  | `0x1402E4F60;0x140A64D30` | 0x3 |
| `SetCatalogTextureStreamingBias` | method |  |  | `0x140A66E10` | 0xe |
| `SetDebugName` | method |  |  | `0x140448630` |  |
| `SetDepthOfField` | method |  |  | `0x1402EBB20` |  |
| `SetDialogChoiceInput` | method |  |  | `0x1407A6F40` |  |
| `SetDifficultyActionVisibilityHelpDistance_0` | method |  |  | `0x1407A6BD0` |  |
| `SetDifficultyActionVisibilityHelpDistance_1` | method |  |  | `0x1407A6C00` |  |
| `SetDifficultyActionVisibilityHelpDistance_2` | method |  |  | `0x1407A6C30` |  |
| `SetDifficultyDialogTimerFactor_0` | method |  |  | `0x1407A6AB0` |  |
| `SetDifficultyDialogTimerFactor_1` | method |  |  | `0x1407A6AE0` |  |
| `SetDifficultyDialogTimerFactor_2` | method |  |  | `0x1407A6B10` |  |
| `SetDifficultyMashFrequencyFactor_0` | method |  |  | `0x1407A6B40` |  |
| `SetDifficultyMashFrequencyFactor_1` | method |  |  | `0x1407A6B70` |  |
| `SetDifficultyMashFrequencyFactor_2` | method |  |  | `0x1407A6BA0` |  |
| `SetDifficultyParTimerFactor_0` | method |  |  | `0x1407A6A20` |  |
| `SetDifficultyParTimerFactor_1` | method |  |  | `0x1407A6A50` |  |
| `SetDifficultyParTimerFactor_2` | method |  |  | `0x1407A6A80` |  |
| `SetDifficultyScriptTimerFactor_0` | method |  |  | `0x1407A6990` |  |
| `SetDifficultyScriptTimerFactor_1` | method |  |  | `0x1407A69C0` |  |
| `SetDifficultyScriptTimerFactor_2` | method |  |  | `0x1407A69F0` |  |
| `SetDifficultyVarName` | method |  |  | `0x1407A67B0` |  |
| `SetDirectory` | method |  |  | `0x140445410` |  |
| `SetDisplayMode` | method |  |  | `0x1402EB040` |  |
| `SetDisplayQuality` | method |  |  | `0x1402EB5E0` |  |
| `SetDisplayResolution` | method |  |  | `0x1402EB0D0` |  |
| `SetDomainCeiling` | method |  |  | `0x140139FF0` |  |
| `SetEntry` | method |  |  | `0x140444360;0x1404484F0` |  |
| `SetEventsEnabled` | method |  |  | `0x140953DA0` |  |
| `SetFXVariable` | method |  |  | `0x140A67CC0` | 0x10;0xd |
| `SetFile` | method |  |  | `0x140445410;0x1404485A0` |  |
| `SetFrameRateLimit` | method |  |  | `0x1402EB3A0` |  |
| `SetGlobalVariableBool` | method |  |  | `0x14045DBE0` |  |
| `SetGlobalVariableComInstance` | method |  |  | `0x14045DD20` |  |
| `SetGlobalVariableFloat` | method |  |  | `0x14045DC80` |  |
| `SetGlobalVariableGameObject` | method |  |  | `0x14045DD30` |  |
| `SetGlobalVariableInt` | method |  |  | `0x14045DC30` |  |
| `SetGlobalVariableString` | method |  |  | `0x14045DCD0` |  |
| `SetGlobalVariableVector4` | method |  |  | `0x14045DD40` |  |
| `SetGoalAction` | method |  |  | `0x140C45A30` |  |
| `SetHDR` | method |  |  | `0x1402EB4F0` |  |
| `SetHeatmapBadColor` | method |  |  | `0x14083E450` |  |
| `SetHeatmapBorderColor` | method |  |  | `0x14083E450` |  |
| `SetHeatmapGoodColor` | method |  |  | `0x14083E450` |  |
| `SetHeatmapMediumColor` | method |  |  | `0x14083E450` |  |
| `SetInputVibrationEnabled` | method |  |  | `0x1407A6C60` |  |
| `SetInstallSpeed` | method |  |  | `0x140139FF0` |  |
| `SetLoadCatalogGraph` | method |  |  | `0x140A65FE0` |  |
| `SetMaterial` | method |  |  | `0x140A49420` |  |
| `SetMaxEntrySize` | method |  |  | `0x140448520` |  |
| `SetMaxHeatmapValues` | method |  |  | `0x1402EAF70` |  |
| `SetMinHeatmapValues` | method |  |  | `0x1402EAF70` |  |
| `SetModelQuality` | method |  |  | `0x1402EB820` |  |
| `SetMonitor` | method |  |  | `0x1402EAF80` |  |
| `SetMotionBlurQuality` | method |  |  | `0x1402EB8B0` |  |
| `SetNextAction` | method |  |  | `0x140C45A40` |  |
| `SetObjectMapping` | method |  |  | `0x14045D690;0x140498B20` |  |
| `SetParticleQuality` | method |  |  | `0x1402EAF70` |  |
| `SetPath` | method |  |  | `0x140445410` |  |
| `SetPlayerEntity` | method |  |  | `0x1407A6730` |  |
| `SetPlayerLightBar` | method |  |  | `0x1407A67A0` |  |
| `SetPoolCapacity` | method |  |  | `0x14045A450` |  |
| `SetPosition` | method | 3 | 3 | `0x140793E00` |  |
| `SetPrefetchOnLoadingScreen` | method |  |  | `0x140A66B50` | 0xb |
| `SetRTPC` | method |  |  | `0x1409F5640` |  |
| `SetResolutionScaling` | method |  |  | `0x1402EB320` |  |
| `SetScale` | method |  |  | `0x1402E2760` |  |
| `SetScreenSpaceReflection` | method |  |  | `0x1402EB9D0` |  |
| `SetScriptToRestore` | method |  |  | `0x1404507A0` |  |
| `SetScriptVersion` | method |  |  | `0x1404443C0` |  |
| `SetShadowQuality` | method |  |  | `0x1402EB790` |  |
| `SetSoundSwitch` | method |  |  | `0x140A493B0` |  |
| `SetSpeed` | method |  |  | `0x140A73E80` |  |
| `SetState` | method |  |  | `0x140A04FA0` |  |
| `SetStoreServices` | method |  |  | `0x1404485D0` |  |
| `SetStoreStaticDB` | method |  |  | `0x140448600` |  |
| `SetSubSurfaceScattering` | method |  |  | `0x1402EBAA0` |  |
| `SetSubtitleDistanceLimit` | method |  |  | `0x140794D00` |  |
| `SetSubtitleForeground` | method |  |  | `0x140794D80` |  |
| `SetSubtitleSize` | method |  |  | `0x140794D20` |  |
| `SetSubtitleVisible` | method |  |  | `0x140794CC0` |  |
| `SetSwitch` | method |  |  | `0x1409F5650` |  |
| `SetText` | method |  |  | `0x140793DB0` |  |
| `SetTextureFiltering` | method |  |  | `0x1402EB700` |  |
| `SetTextureQuality` | method |  |  | `0x1402EB670` |  |
| `SetVSync` | method |  |  | `0x1402EB400` |  |
| `SetVisible` | method |  |  | `0x1402E4F90` |  |
| `SetVisibleSubPart` | method |  |  | `0x1402E4FC0` |  |
| `SetVolumetricLighting` | method |  |  | `0x1402EB940` |  |
| `Show` | method | 0 | 3556 | `0x14094B730` |  |
| `ShowCatalog` | method |  |  | `0x140A65110` |  |
| `Shuffle` | method |  |  | `0x1405A0790` |  |
| `SpawnWithSpawner` | method |  |  | `0x140CD1460` |  |
| `Start` | method | 0 | 200 | `0x1404766A0;0x1404DEB80;0x140943550` | 0x5 |
| `StartBenchmark` | method |  |  | `0x1402EAF60` |  |
| `StartWind` | method |  |  | `0x14070B090` |  |
| `Stop` | method | 0 | 242 | `0x1404766C0;0x1404DEBB0;0x140943580` |  |
| `StopBenchmark` | method |  |  | `0x1402EAF60` |  |
| `StopLookAt` | method |  |  | `0x140A73EB0` |  |
| `StopWind` | method |  |  | `0x14070B0D0` |  |
| `SubSceneEnd` | method |  |  | `0x140A18240` |  |
| `SubSceneStart` | method |  |  | `0x140A18210` |  |
| `Teleport` | method |  |  | `0x1402E24F0` | 0x8 |
| `Terminate` | method |  |  | `0x140CCC8B0` |  |
| `TestObject` | method |  |  | `0x14045D6E0` |  |
| `TriggerStairs` | method |  |  | `0x140435380` | 0xd |
| `UTurn` | method |  |  | `0x140A182F0` | 0x5 |
| `Unload` | method |  |  | `0x140A65680` |  |
| `UnloadBase` | method |  |  | `0x140A664D0` |  |
| `UnloadCatalogGraph` | method |  |  | `0x140A659C0` |  |
| `UnloadGraphics` | method |  |  | `0x140A669B0` |  |
| `Unlock` | method |  |  | `0x140869A00` |  |
| `Unregister` | method |  |  | `0x14045A290` | 0xa |
| `UnregisterActiveUser` | method |  |  | `0x14086A280` |  |
| `UnregisterActiveUsers` | method |  |  | `0x14086A290` |  |
| `UnregisterChildren` | method |  |  | `0x14045A2A0` |  |
| `UnregisterObject` | method |  |  | `0x14045D670;0x140498B10` |  |
| `UnregisterScriptEventOverride` | method |  |  | `0x14045D760` |  |
| `UnregisterScriptEventOverrides` | method |  |  | `0x14045D770` |  |
| `UpdateAppeal` | method |  |  | `0x140CD2590` |  |
| `WriteToFile` | method |  |  | `0x1402EAEB0` |  |

### DISPLAY (0x0FA3, registrar `0x140843380`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `CULRestoreDefault` | method |  |  | `0x1408494E0` | 0xe |
| `CULSetShadowBlurRadius` | method |  |  | `0x140848700` | 0xe;0xd |
| `CULSetShadowPCSS` | method |  |  | `0x140848DF0` | 0xe;0xb |
| `CULSetShadowResolutionMax` | method |  |  | `0x140848A70` | 0xe |
| `CULSetShadowScattering` | method |  |  | `0x140849170` | 0xe;0xd |
| `ContainerApplyDefaultSettings` | method |  |  | `0x14084EF00` |  |
| `ContainerClearDefaultBackgroundColor` | method |  |  | `0x14084FA30` |  |
| `ContainerClearDefaultBorderColor` | method |  |  | `0x14084F8B0` |  |
| `ContainerClearDefaultBorderSizes` | method |  |  | `0x14084F730` |  |
| `ContainerRunLayoutAnim` | method |  |  | `0x14084D490` | 0xfea;0xe |
| `ContainerRunLayoutAnimFromCurrent` | method |  |  | `0x14084D740` | 0xfea;0xe |
| `ContainerSetAdditiveViewportAnimType` | method |  |  | `0x14084D9F0` | 0xe |
| `ContainerSetBackgroundColor` | method |  |  | `0x14084DF40` | 0xe |
| `ContainerSetBorderColor` | method |  |  | `0x14084DDA0` | 0xe |
| `ContainerSetBorderSizes` | method |  |  | `0x14084DB70` | 0xd |
| `ContainerSetCinemascopeLayout` | method |  |  | `0x140849DB0` |  |
| `ContainerSetDefaultBackgroundColor` | method |  |  | `0x14084F510` | 0xe |
| `ContainerSetDefaultBorderColor` | method |  |  | `0x14084F2F0` | 0xe |
| `ContainerSetDefaultBorderSizes` | method |  |  | `0x14084F070` | 0xd |
| `ContainerSetFullscreenLayout` | method |  |  | `0x140849BE0` |  |
| `ContainerSetLayout` | method |  |  | `0x140849980` | 0xfea |
| `EnableAmbientOcclusion` | method |  |  | `0x140850AF0` | 0xb |
| `EnableAntiAliasing` | method |  |  | `0x140849830` | 0xb |
| `EnableHdr` | method |  |  | `0x14085AA20` | 0xb |
| `FreeCamSetOrthogonal` | method |  |  | `0x14085B3D0` | 0xb |
| `FreeCamSetScale` | method |  |  | `0x14085B5E0` | 0xd |
| `GetCameraDirector` | method |  |  | `0x14085B1E0` | 0xe;0x106c |
| `GetGammaMenuSetting` | method |  |  | `0x14085A8A0` | 0xd |
| `GetSafeAreaRatio` | method |  |  | `0x14085B050` | 0xd |
| `GetSceneBoundingBox` | method |  |  | `0x14085B7E0` | 0xd |
| `IsCameraDirectorDebugInfo` | method |  |  | `0x1408590F0` | 0xb |
| `IsCameraQuickScriptDebugInfo` | method |  |  | `0x1408594F0` | 0xb |
| `IsHdrEnable` | method |  |  | `0x14085ABC0` | 0xb |
| `IsHdrPossible` | method |  |  | `0x14085AD30` | 0xb |
| `ResetMotionBlur` | method |  |  | `0x140850C80` |  |
| `RunLayoutAnim` | method |  |  | `0x1408505A0` | 0xfea;0xe |
| `RunLayoutAnimFromCurrent` | method |  |  | `0x140850850` | 0xfea;0xe |
| `SetAdditiveViewportAnimType` | method |  |  | `0x14084D9F0` | 0xe |
| `SetCinemascopeLayout` | method |  |  | `0x14084FEE0` |  |
| `SetColorGradingParameters` | method |  |  | `0x140859E60` | 0x19;0xd;0xe |
| `SetCurrentContainerID` | method |  |  | `0x140850180` | 0xe |
| `SetDebugSplitLayout` | method |  |  | `0x14085A160` |  |
| `SetDefaultShading` | method |  |  | `0x140859AF0` | 0xb |
| `SetEmptyLayout` | method |  |  | `0x140850030` |  |
| `SetGammaMenuSetting` | method |  |  | `0x14085A720` | 0xd |
| `SetGlobalDofBlur` | method |  |  | `0x14084A980` | 0xd |
| `SetHSplitLayout` | method |  |  | `0x140850300` |  |
| `SetLayout` | method |  |  | `0x14084FBB0` | 0xfea |
| `SetPostProcessing` | method |  |  | `0x140859C90` | 0x7d7 |
| `SetSafeAreaRatio` | method |  |  | `0x14085AEB0` | 0xd |
| `SetShowFPS` | method |  |  | `0x140858850` | 0xb |
| `SetSimpleLayout` | method |  |  | `0x14084FD90` |  |
| `SetVSplitLayout` | method |  |  | `0x140850450` |  |
| `SetVSync60` | method |  |  | `0x14085C790` | 0xb |
| `SetViewportList` | method |  |  | `0x14084AD30` | 0x81d |
| `SetWindDir` | method |  |  | `0x14085BA00` | 0xd |
| `SetWindParams` | method |  |  | `0x14085BC00` | 0xd |
| `SetWindType` | method |  |  | `0x14085BEA0` | 0xe |
| `ShowCameraBehaviorDebugInfo` | method |  |  | `0x140859230` | 0xb |
| `ShowCameraDirectorDebugInfo` | method |  |  | `0x140858F90` | 0xb |
| `ShowCameraQuickScriptDebugInfo` | method |  |  | `0x140859390` | 0xb |
| `TakeCapturePng` | method |  |  | `0x14085C740` |  |
| `TakeHighResScreenShot` | method |  |  | `0x140858640` | 0x10;0xe;0xb |
| `TakeScreenShot` | method |  |  | `0x1408584F0` | 0x10 |
| `ToggleFreeCam` | method |  |  | `0x14084C640` | 0xe |
| `ViewportAddIhmElement` | method |  |  | `0x140857FA0` | 0xe;0x830;0xb |
| `ViewportApplyCameraBehavior` | method |  |  | `0x14084BCF0` | 0xe;0x1067 |
| `ViewportAttachPostBehavior` | method |  |  | `0x14084B870` | 0xe;0x1067 |
| `ViewportBloomEnable` | method |  |  | `0x140852450` | 0xe;0xb |
| `ViewportBloomOffset` | method |  |  | `0x1408528B0` | 0xe;0xd |
| `ViewportBloomReplace` | method |  |  | `0x1408526B0` | 0xe;0xd |
| `ViewportBloomRestore` | method |  |  | `0x140852AB0` | 0xe |
| `ViewportClearCameraBehavior` | method |  |  | `0x14084B410` | 0xe |
| `ViewportDebugShowRealCamera` | method |  |  | `0x14084AF80` | 0xe;0xb |
| `ViewportDepthOfFieldEnable` | method |  |  | `0x140850DE0` | 0xe;0xb |
| `ViewportDepthOfFieldGetFar` | method |  |  | `0x1408543E0` | 0xe |
| `ViewportDepthOfFieldGetFocusPlane` | method |  |  | `0x140854660` | 0xe |
| `ViewportDepthOfFieldGetFocusRange` | method |  |  | `0x1408548E0` | 0xe |
| `ViewportDepthOfFieldGetFocusSafeRange` | method |  |  | `0x140854B60;0x140854DE0` | 0xe |
| `ViewportDepthOfFieldSetCircleOfConfusion` | method |  |  | `0x140851710` | 0xe;0xd |
| `ViewportDepthOfFieldSetFar` | method |  |  | `0x140851050` | 0xe;0xd |
| `ViewportDepthOfFieldSetFocusBias` | method |  |  | `0x140857750` | 0xe;0xd |
| `ViewportDepthOfFieldSetFocusPlane` | method |  |  | `0x140851200` | 0xe;0xd |
| `ViewportDepthOfFieldSetFocusRange` | method |  |  | `0x1408513B0` | 0xe;0xd |
| `ViewportDepthOfFieldSetFocusSafeRange` | method |  |  | `0x140851560` | 0xe;0xd |
| `ViewportDetachPostBehavior` | method |  |  | `0x14084BAE0` | 0xe;0x1067 |
| `ViewportDisableFreeCam` | method |  |  | `0x14084CE70` | 0xe |
| `ViewportDisplay3D` | method |  |  | `0x140858AB0` | 0xe;0xb |
| `ViewportEnableSkeleton` | method |  |  | `0x14084E800` | 0xb |
| `ViewportEnableWireFrame` | method |  |  | `0x14084E5C0` | 0xe;0xb |
| `ViewportForceTriggerCameraZones` | method |  |  | `0x14084D000` | 0xe;0x109e |
| `ViewportGetBrightBlurRadius` | method |  |  | `0x1408552E0` | 0xe |
| `ViewportGetBrightIntensity` | method |  |  | `0x140855A60` | 0xe |
| `ViewportGetBrightMax` | method |  |  | `0x1408557E0` | 0xe |
| `ViewportGetBrightThreshold` | method |  |  | `0x140855560` | 0xe |
| `ViewportGetCamFOV` | method |  |  | `0x140857CD0` | 0xe;0xd |
| `ViewportGetCamFocal` | method |  |  | `0x140857900` | 0xe;0xd |
| `ViewportGetCamZoomLevel` | method |  |  | `0x140857AC0` | 0xe;0xd |
| `ViewportGetCameraBehavior` | method |  |  | `0x14084B600` | 0xe;0x1067 |
| `ViewportGetCameraPosition` | method |  |  | `0x14084D220` | 0xe |
| `ViewportGetCloseUpLightingManager` | method |  |  | `0x140859860` | 0xe;0x88c |
| `ViewportGetSceneGraph` | method |  |  | `0x140858CF0` | 0xe |
| `ViewportGhostsEnable` | method |  |  | `0x140852C10` | 0xe;0xb |
| `ViewportGhostsGetDiffraction` | method |  |  | `0x140856130` | 0xe |
| `ViewportGhostsGetIntensity` | method |  |  | `0x140856300` | 0xe |
| `ViewportGhostsSetDiffraction` | method |  |  | `0x140852D90` | 0xe;0xd |
| `ViewportGhostsSetIntensity` | method |  |  | `0x140852F10` | 0xe;0xd |
| `ViewportHDRGetExposure` | method |  |  | `0x140855060` | 0xe |
| `ViewportHDRSetExposure` | method |  |  | `0x1408518C0` | 0xe;0xd |
| `ViewportIsBloomEnable` | method |  |  | `0x140855CE0` | 0xe |
| `ViewportIsDepthOfFieldEnable` | method |  |  | `0x140854160` | 0xe |
| `ViewportIsGhostsEnable` | method |  |  | `0x140855F60` | 0xe |
| `ViewportIsMotionBlurEnable` | method |  |  | `0x1408573D0` |  |
| `ViewportIsStarsEnable` | method |  |  | `0x1408564D0` | 0xe |
| `ViewportMakeFreeCam` | method |  |  | `0x14084BF50` | 0xe |
| `ViewportMakeSpecificFreeCam` | method |  |  | `0x14084C8B0` | 0xe;0xfe8 |
| `ViewportMotionBlurEnable` | method |  |  | `0x140853E60` | 0xb |
| `ViewportMotionBlurGetShutterSpeed` | method |  |  | `0x1408575A0` |  |
| `ViewportMotionBlurSetShutterSpeed` | method |  |  | `0x140853FF0` | 0xe |
| `ViewportReSetCameraShader` | method |  |  | `0x14084A740` | 0xe |
| `ViewportRemoveIhmElement` | method |  |  | `0x140858260` | 0xe;0x830 |
| `ViewportSetBackgroundColor` | method |  |  | `0x14084EC10` | 0xe |
| `ViewportSetBorderSizes` | method |  |  | `0x14084E990` | 0xe;0xd |
| `ViewportSetBrightBlurRadius` | method |  |  | `0x140851B10` | 0xe;0xd |
| `ViewportSetBrightIntensity` | method |  |  | `0x140852200` | 0xe;0xd |
| `ViewportSetBrightMax` | method |  |  | `0x140851FB0` | 0xe;0xd |
| `ViewportSetBrightThreshold` | method |  |  | `0x140851D60` | 0xe;0xd |
| `ViewportSetCameraBehavior` | method |  |  | `0x14084B1A0` | 0xe;0x1067 |
| `ViewportSetCameraShader` | method |  |  | `0x14084A170` | 0xe;0x87d |
| `ViewportSetCameraShaderAndLowRes` | method |  |  | `0x14084A420` | 0xe;0x87d |
| `ViewportSetDefaultLighting` | method |  |  | `0x140859630` | 0xe;0xb |
| `ViewportSetFarClipping` | method |  |  | `0x140849F80` | 0xe;0xd |
| `ViewportSetFreeCamFov` | method |  |  | `0x14084CC30` | 0xd |
| `ViewportSetNearClipping` | method |  |  | `0x14084AB40` | 0xe;0xd |
| `ViewportSetOpacity` | method |  |  | `0x14084E3B0` | 0xe;0xd |
| `ViewportSetVisible` | method |  |  | `0x14084E160` | 0xe;0xb |
| `ViewportStarsEnable` | method |  |  | `0x140853090` | 0xe;0xb |
| `ViewportStarsGetAngle` | method |  |  | `0x140857150` | 0xe |
| `ViewportStarsGetBranchesCount` | method |  |  | `0x140856750` | 0xe |
| `ViewportStarsGetDiffraction` | method |  |  | `0x1408569D0` | 0xe |
| `ViewportStarsGetIntensity` | method |  |  | `0x140856C50` | 0xe |
| `ViewportStarsGetSize` | method |  |  | `0x140856ED0` | 0xe |
| `ViewportStarsSetAngle` | method |  |  | `0x140853C10` | 0xe;0xd |
| `ViewportStarsSetBranchesCount` | method |  |  | `0x1408532F0` | 0xe |
| `ViewportStarsSetDiffraction` | method |  |  | `0x140853520` | 0xe;0xd |
| `ViewportStarsSetIntensity` | method |  |  | `0x140853770` | 0xe;0xd |
| `ViewportStarsSetSize` | method |  |  | `0x1408539C0` | 0xe;0xd |
| `ViewportStartFreeCamAttach` | method |  |  | `0x14084C120` | 0xfda |
| `ViewportStopFreeCamAttach` | method |  |  | `0x14084C3C0` |  |
| `DisableSequenceCameras` | property |  |  |  | 0xe |
| `EnableSequenceCameras` | property |  |  |  | 0xe |
| `GetBrightnessMenuSetting` | property |  |  |  | 0xe |
| `SetBrightnessMenuSetting` | property |  |  |  | 0xe |
| `SetGammaCorrection` | property |  |  |  | 0xd |
| `SetWorld` | property |  |  |  | 0xfb1 |
| `SetupInterpolator` | property |  |  |  | 0xe;0xd |
| `ViewportForceEnableMovieFx` | property |  |  |  | 0xe;0xb |
| `ViewportGetUsePvs` | property |  |  |  | 0xe;0xb |
| `ViewportSetUsePvs` | property |  |  |  | 0xe;0xb |

### SCRIPT_ENTITY_ABC (0x0FDA, registrar `0x1408A0ED0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ActivateBin` | method |  |  | `0x1408B3860` | 0x10 |
| `ActivateBinEnd` | method |  |  | `0x1408B3A80` | 0x10 |
| `ApplyShaderController` | method | 2 | 1016 | `0x1408AFA50` | 0x10;0xd |
| `Attach` | method | 3 | 827 | `0x1408B2820` | 0xfda;0x10;0xb |
| `CreateAnimLayer` | method |  |  | `0x1408B5BD0` | 0x10;0xe |
| `DeactivateBin` | method |  |  | `0x1408B3CA0` | 0x10 |
| `DeleteDynamicChain` | method | 1 | 1 | `0x1408BC670` | 0x10 |
| `Detach` | method |  |  | `0x1408B2CF0` | 0xfda |
| `DetachAll` | method | 0 | 58 | `0x1408B2B30` |  |
| `DisplayMotionGraphDebugInfos` | method |  |  | `0x1408B5110` | 0xb |
| `DumpEntityStructure` | method |  |  | `0x1408B7FB0` |  |
| `EnableCatalogVersionDisplay` | method |  |  | `0x1408B1020` | 0xb |
| `EnableDynamicChain` | method | 2 | 4 | `0x1408BC910` | 0x10;0xb |
| `EnableLights` | method |  |  | `0x1408B0CE0` | 0xb |
| `EnableLodMotionKit` | method |  |  | `0x1408ABA80` | 0xb |
| `EnableMeshStreaming` | method | 1 | 33 | `0x1408B9E80` | 0xb |
| `EnableMotionGraphTweaker` | method |  |  | `0x1408B5180` | 0xb |
| `EnableMotionKit` | method | 1 | 69 | `0x1408AA430` | 0xb |
| `EnableParticles` | method |  |  | `0x1408AAC80` | 0xb |
| `EnableSpecificParticles` | method |  |  | `0x1408AA860` | 0xe;0xb |
| `EnableSpecificParticlesImmediately` | method |  |  | `0x1408AAA70` | 0xe;0xb |
| `FadeInMotionGraph` | method | 1 | 478 | `0x1408B78A0` | 0xe |
| `ForceHighDef` | method | 1 | 178 | `0x1408B97F0` | 0xb |
| `ForceLowDef` | method |  |  | `0x1408B9540` | 0xb |
| `GetAddress` | method | 0 | 31 | `0x1408B54E0` | 0xfe8 |
| `GetAngleRelativeToMe` | method |  |  | `0x1408B91F0` | 0xfda;0xd |
| `GetAnimLength` | method |  |  | `0x1408AC1F0` | 0xe;0xb;0xd |
| `GetCurrentFrame` | method |  |  | `0x1408AC4F0` | 0xd |
| `GetDistanceToAddress` | method |  |  | `0x1408AFFD0` | 0xfe8;0xd |
| `GetDistanceToEntity` | method |  |  | `0x1408AFCB0` | 0xfda;0xd |
| `GetEnableDisplayDebug` | method |  |  | `0x1408B8210` | 0xb |
| `GetEnableTextDebug` | method |  |  | `0x1408B8320` | 0xb |
| `GetEntity` | method | 0 | 26 | `0x1408B1870` | 0x7d6 |
| `GetFXVariable` | method |  |  | `0x1408B15F0` | 0x10;0xd |
| `GetForceHighDef` | method |  |  | `0x1408BA2E0` | 0xb |
| `GetForceLowDef` | method |  |  | `0x1408BA070` | 0xb |
| `GetGlobalPosition` | method | 0 | 2 | `0x1408A58C0` | 0x19 |
| `GetGlobalRotation` | method |  |  | `0x1408A5C40` | 0x12 |
| `GetLightsState` | method |  |  | `0x1408B0E70` | 0xb |
| `GetNode` | method |  |  | `0x1408A5FB0` |  |
| `GetPhysicsFromCatalogDisabledByDefault` | method |  |  | `0x1408B8130` | 0xb |
| `GetShaderController` | method |  |  | `0x1408AF6D0` | 0x10 |
| `Hide` | method | 0 | 3220 | `0x1408A4C10` |  |
| `ImportMotionGraphFromXml` | method |  |  | `0x1408B4EB0` | 0x10;0x2a |
| `InvokeFXEventAt` | method |  |  | `0x1408B1F90` | 0x10;0xd;0x19 |
| `InvokeFXEventInterpolate` | method |  |  | `0x1408B22F0` | 0x10;0xd;0x19 |
| `InvokeFXEventNow` | method | 1 | 1666 | `0x1408B1A20` | 0x10 |
| `InvokeFxEvent` | method | 3 | 131 | `0x1408B1CB0` | 0x10;0xd |
| `IsAnimEventActive` | method |  |  | `0x1408B7050` | 0x10;0xb |
| `IsMotionGraphTagActive` | method |  |  | `0x1408B6870` | 0x10;0xb |
| `IsPlaying` | method |  |  | `0x1408A73C0` | 0xb |
| `LoadAttachments` | method | 3 | 67 | `0x1408B3200` | 0x10;0xb |
| `LoadDynamicChain` | method | 1 | 8 | `0x1408BC430` | 0x10 |
| `LockMotionGraphFloatParameter` | method | 2 | 1062 | `0x1408B6640` | 0x10;0xb |
| `MapHierarchy` | method |  |  | `0x1408A6BE0` | 0xfda |
| `Move` | method | 4 | 3 | `0x1408BAAA0` | 0xd;0xb |
| `MoveX` | method |  |  | `0x1408BAD40` | 0xd;0xb |
| `MoveY` | method | 2 | 1 | `0x1408BAF70` | 0xd;0xb |
| `MoveZ` | method | 2 | 1 | `0x1408BB1A0` | 0xd;0xb |
| `OrientToAddress` | method |  |  | `0x1408A5370` | 0xfe8 |
| `OrientToCharacter` | method |  |  | `0x1408A51A0` | 0xfa6 |
| `OrientToScriptObject` | method |  |  | `0x1408A5540` | 0xfa5 |
| `PauseAnim` | method |  |  | `0x1408A7860` |  |
| `PauseGMK` | method |  |  | `0x1408AEBD0` | 0xb;0xe |
| `PlayAnim` | method |  |  | `0x1408A8970` | 0x7f1;0xe;0xb |
| `PlayAnimationWithEntityBoneOffset` | method |  |  | `0x1408A98C0` | 0x7f1;0xfda;0x10;0xe;0xb |
| `PlayAnimationWithEntityOffset` | method |  |  | `0x1408A9490` | 0x7f1;0xfda;0xe;0xb |
| `PlayAnimationWithOffset` | method |  |  | `0x1408A9090` | 0x7f1;0xfe8;0xe;0xb |
| `PlayMixAnim` | method |  |  | `0x1408AA0E0` | 0x7f1;0xe;0xb |
| `PlayStreamableAnim` | method |  |  | `0x1408A8C90` | 0x867;0xe;0xb |
| `RegisterVariablesClient` | method |  |  | `0x1408B9450` |  |
| `RemoveAnimLayer` | method |  |  | `0x1408B5DF0` | 0x10 |
| `ResumeAnim` | method |  |  | `0x1408A7A10` |  |
| `RetriggerZones` | method | 0 | 40 | `0x1408B7E00` |  |
| `RotateX` | method |  |  | `0x1408BB800` | 0xd |
| `RotateY` | method |  |  | `0x1408BB9E0` | 0xd |
| `RotateYXZ` | method |  |  | `0x1408BB5B0` | 0xd |
| `RotateZ` | method |  |  | `0x1408BBBC0` | 0xd |
| `SaveAttachments` | method | 3 | 73 | `0x1408B2F70` | 0x10;0xb |
| `SetAnimEventMinDelay` | method |  |  | `0x1408B75D0` | 0x10;0xd |
| `SetAnimEventThreshold` | method |  |  | `0x1408B7300` | 0x10;0xd |
| `SetAnimMirrored` | method |  |  | `0x1408B7C70` | 0xb |
| `SetCurrentFrame` | method |  |  | `0x1408A6800` | 0xe |
| `SetCustomPass` | method |  |  | `0x1408B3EE0` | 0xb;0x13 |
| `SetEnableCastShadows` | method |  |  | `0x1408B8EB0` | 0xb |
| `SetEnableReceiveCloseUpShadows` | method |  |  | `0x1408B8FC0` | 0xb |
| `SetEntity` | method |  |  | `0x1408A6150` | 0x7d6 |
| `SetFXVariable` | method |  |  | `0x1408B1370` | 0x10;0xd |
| `SetGenericMotionKit` | method |  |  | `0x1408AAE70` | 0x1091;0x108a |
| `SetGenericMotionKitWithVariableConnector` | method |  |  | `0x1408AB1D0` | 0x1091;0x108a;0x2a |
| `SetGlobalPosition` | method |  |  | `0x1408A5710` | 0x19 |
| `SetGlobalRotation` | method |  |  | `0x1408A5AA0` | 0x12 |
| `SetHierarchyLodDistanceFactor` | method | 1 | 1 | `0x1408AEFD0` | 0xd |
| `SetLODRange` | method |  |  | `0x1408AEE10` | 0xd |
| `SetLocalOffset` | method | 6 | 296 | `0x1408BBDA0` | 0xd |
| `SetLodBias` | method | 1 | 1 | `0x1408B90D0` | 0xe |
| `SetManualTimer` | method |  |  | `0x1408A69E0` | 0xb |
| `SetMeshLodBias` | method |  |  | `0x1408B3490` | 0xe |
| `SetMeshLodDistanceFactor` | method |  |  | `0x1408B3670` | 0xd |
| `SetMinimalAnimation` | method | 1 | 10 | `0x1408AB8E0` | 0xe |
| `SetMotionGraph` | method |  |  | `0x1408B4C70` | 0x1280 |
| `SetMotionGraphFloatParameter` | method | 2 | 1320 | `0x1408B6410` | 0x10;0xd |
| `SetMotionGraphImpulseConfig` | method |  |  | `0x1408B5FE0` | 0x3a99 |
| `SetMotionGraphImpulseHandlerAlwaysActive` | method |  |  | `0x1408B7AB0` | 0xb |
| `SetMotionGraphRequest` | method |  |  | `0x1408B61D0` | 0x10;0xb |
| `SetMotionGraphStateFromTags` | method | 1 | 133 | `0x1408B6E40` | 0x10 |
| `SetMotionGraphTagThreshold` | method |  |  | `0x1408B6B30` | 0x10;0xd |
| `SetOrientation` | method | 3 | 2 | `0x1408A6530` | 0xd |
| `SetPhysicsFromCatalogDisabledByDefault` | method |  |  | `0x1408B80F0` | 0xb |
| `SetPosition` | method | 3 | 3 | `0x1408A6330` | 0xd |
| `SetPositionAndRotation` | method |  |  | `0x1408A7590` | 0xd |
| `SetShaderController` | method |  |  | `0x1408AF500` | 0x10 |
| `SetShouldBeCloned` | method |  |  | `0x1408AEA40` | 0xb |
| `SetTextureStreamingBias` | method | 1 | 222 | `0x1408B9AC0` | 0xe |
| `SetTriggerLoadigns` | method | 1 | 1 | `0x1408A5020` | 0xb |
| `SetWallDetectionEnabled` | method |  |  | `0x1408B5A00` | 0xb |
| `Show` | method | 0 | 3556 | `0x1408A4DB0` |  |
| `StopAllAnim` | method |  |  | `0x1408A9F30` |  |
| `StopAnim` | method |  |  | `0x1408A9D80` |  |
| `StopMixAnim` | method |  |  | `0x1408AA680` | 0xe |
| `SyncMotionKit` | method | 2 | 6 | `0x1408ABC70` | 0xfda;0x10 |
| `TeleportToAddress` | method |  |  | `0x1408A7BC0` | 0xfe8 |
| `TeleportToAddressWithAnimOffset` | method | 4 | 9 | `0x1408A8250` | 0xfe8;0x7f1;0xb;0xd |
| `TeleportToAddressWithAnimPose` | method | 6 | 37 | `0x1408A85A0` | 0xfe8;0x7f1;0xb;0xd |
| `TeleportToEntity` | method |  |  | `0x1408BC160` | 0xfda |
| `TeleportToGround` | method |  |  | `0x1408B5330` |  |
| `TeleportToZone` | method |  |  | `0x1408A7FD0` | 0xfc5 |
| `UnloadGenericMotionKit` | method |  |  | `0x1408AB580` |  |
| `UnmapHierarchy` | method | 0 | 11 | `0x1408A6E20` |  |
| `UnsetGenericMotionKit` | method | 0 | 45 | `0x1408AB730` |  |
| `UnsyncMotionKit` | method | 0 | 17 | `0x1408ABFC0` |  |
| `EnableHeadAnimo` | property |  |  |  | 0xb |
| `EnableMotionGraphImpulseHandler` | property |  |  |  | 0xb |
| `MapHierarchyExt` | property |  |  |  | 0xfda;0x10 |
| `SetAnimEventFootLodDistance` | property |  |  |  | 0xd |
| `SetEnableDisplayDebug` | property |  |  |  | 0xb |
| `SetEnableTextDebug` | property |  |  |  | 0xb |
| `SetGenericMotionKitWithContext` | property |  |  |  | 0x1091;0x108a;0x10 |
| `UseMotionGraphPadMapping` | property |  |  |  | 0xb |

### GAME_MANAGER (0x1078, registrar `0x1407BD790`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ActivateInterfaces` | method |  |  | `0x140131250` |  |
| `AddBigFile` | method |  |  | `0x1407C9500` | 0x10 |
| `AddContainer` | method |  |  | `0x1407C1510` | 0xff9 |
| `AddContainerDemoPatch` | method |  |  | `0x1407C1780` | 0xff9;0xb |
| `AddOnScreenDebugOutput` | method | 1 | 20 | `0x1407C2F20` | 0x10 |
| `CleanInterscene` | method | 0 | 1 | `0x1407BD100` |  |
| `ClearAlias` | method |  |  | `0x1407C4840` |  |
| `ClearPersistentMpars` | method |  |  | `0x1407CAF00` |  |
| `DialogClearOffsetBoneName` | method |  |  | `0x1407BD630` |  |
| `DialogSetAddress` | method |  |  | `0x1407C5CB0` | 0xfe8 |
| `DialogSetCharacter` | method |  |  | `0x1407C5A30` | 0xfa6 |
| `DialogSetDeform` | method |  |  | `0x1407C5910` | 0xd |
| `DialogSetGlobalOffset` | method |  |  | `0x1407C5DF0` | 0x19 |
| `DialogSetLocalOffset` | method |  |  | `0x1407C5E90` | 0x19 |
| `DialogSetObject` | method |  |  | `0x1407C5B70` | 0xfa5 |
| `DialogSetOffsetBoneName` | method |  |  | `0x1407C5700` | 0x10 |
| `DialogSetTextSizeFactor` | method |  |  | `0x1407C5830` | 0xd |
| `DialogSetViewportID` | method |  |  | `0x1407C7A30` | 0xe |
| `DialogsSetDialog1XDiffOffset` | method |  |  | `0x1407C52A0` | 0xd |
| `DialogsSetDialog1XStaticOffset` | method |  |  | `0x1407C51C0` | 0xd |
| `DialogsSetDialog1YDiffOffset` | method |  |  | `0x1407C5460` | 0xd |
| `DialogsSetDialog1YStaticOffset` | method |  |  | `0x1407C5380` | 0xd |
| `DialogsSetDialog1ZDiffOffset` | method |  |  | `0x1407C5620` | 0xd |
| `DialogsSetDialog1ZStaticOffset` | method |  |  | `0x1407C5540` | 0xd |
| `FrameRecorderJSONSnapshot` | method |  |  | `0x1407BD500` | 0x10 |
| `FrameRecorderSnapshot` | method |  |  | `0x1407BD3D0` | 0x10 |
| `FrameRecorderStart` | method |  |  | `0x1407BD2A0` | 0x10 |
| `FrameRecorderStop` | method |  |  | `0x1407BD630` |  |
| `GetAudioLanguage` | method |  |  | `0x1407C5F30` | 0xe |
| `GetCurrentStoryBoard` | method |  |  | `0x1407C2730` | 0x107e |
| `GetDifficultyLevel` | method |  |  | `0x1407C83D0` | 0xe |
| `GetDisplay` | method | 0 | 3 | `0x1407C2580` | 0xfa3 |
| `GetGameManager` | method |  |  | `0x1407C74E0` | 0x7d6 |
| `GetGameManagerById` | method |  |  | `0x1407C7840` | 0xe;0x1078 |
| `GetHideMparsInIconicMode` | method |  |  | `0x1407C9BC0` | 0xb |
| `GetIconicSelectionScoreCamBased` | method |  |  | `0x1407C9AE0` | 0xb |
| `GetIhmLanguage` | method |  |  | `0x1407C6270` | 0xe |
| `GetKernelVersionString` | method |  |  | `0x1407C4E40` | 0x10 |
| `GetSubtitleLanguage` | method |  |  | `0x1407C6760` | 0xe |
| `GetSystemLanguage` | method | 0 | 8 | `0x1407C65B0` | 0xe |
| `GetUserMasterVolume` | method |  |  | `0x1407C7160` | 0xd |
| `GetUserMusicVolume` | method |  |  | `0x1407C7320` | 0xd |
| `GetUserSoundVolume` | method |  |  | `0x1407C7400` | 0xd |
| `GetUserVoiceVolume` | method |  |  | `0x1407C7240` | 0xd |
| `GetWorld` | method | 0 | 6 | `0x1407C28E0` | 0xfb1 |
| `GetWorldRunningContainersCount` | method |  |  | `0x1407C9CA0` | 0xe |
| `InstallTheme` | method |  |  | `0x1407C7C50` | 0x10 |
| `IsAudioLanguageAvailable` | method |  |  | `0x1407C6C50` | 0xe;0xb |
| `IsGameInstalled` | method |  |  | `0x1407C80C0` | 0xb |
| `IsGuiLanguageAvailable` | method |  |  | `0x1407C6E00` | 0xe;0xb |
| `IsLanguageAvailable` | method |  |  | `0x1407C6AA0` | 0xe;0xb |
| `IsSubtitleLanguageAvailable` | method |  |  | `0x1407C6FB0` | 0xe;0xb |
| `LockFrameRate` | method | 1 | 4 | `0x1407C3370` | 0xd |
| `OpenStore` | method |  |  | `0x1407C7E50` |  |
| `PauseAllSequence` | method |  |  | `0x1407C89F0` |  |
| `PauseGame` | method | 0 | 1 | `0x1407C1CB0` |  |
| `Pause_Internal` | method |  |  | `0x1407C1EA0` |  |
| `PreloadData` | method |  |  | `0x1407C3120` | 0xe |
| `ReadScriptVariables` | method |  |  | `0x1407C5010` |  |
| `RemoveAlias` | method |  |  | `0x1407C44D0` | 0x10 |
| `RemoveBigFile` | method |  |  | `0x1407C9670` | 0x10 |
| `RemoveContainer` | method |  |  | `0x1407C1A40` | 0xff9 |
| `ResumeAllSequence` | method |  |  | `0x1407C8BA0` |  |
| `ResumeGame` | method | 0 | 2 | `0x1407C2040` |  |
| `Resume_Internal` | method |  |  | `0x1407C2230` |  |
| `RunLuaFile` | method |  |  | `0x1407C3E50` | 0x10 |
| `SetActive` | method | 1 | 5862 | `0x1407C2A90` |  |
| `SetAddressAlias` | method |  |  | `0x1407C4A00` | 0x10;0xfe8 |
| `SetAlias` | method | 3 | 4 | `0x1407C3F90` | 0x10;0xfda |
| `SetAllCharactersLodDistanceFactor` | method |  |  | `0x1407C9830` | 0xd |
| `SetAudioLanguage` | method | 1 | 3 | `0x1407C60E0` | 0xe |
| `SetCallOnInit` | method |  |  | `0x1407C9320` | 0xb |
| `SetDifficultyLevel` | method |  |  | `0x1407C8270` | 0xe |
| `SetFullBodyAliases` | method |  |  | `0x1407C4270` | 0x10;0xfda |
| `SetHideMparsInIconicMode` | method |  |  | `0x1407BD630` | 0xb |
| `SetIconicSelectionScoreCamBased` | method |  |  | `0x1407BD630` | 0xb |
| `SetIhmLanguage` | method | 1 | 4 | `0x1407C6420` | 0xe |
| `SetIntersceneVideo` | method |  |  | `0x1407C9E80` | 0x10 |
| `SetMegaVideoMode` | method |  |  | `0x1407C8690` | 0xb |
| `SetRenderAllZones` | method |  |  | `0x1407C46E0` | 0xb |
| `SetSubtitleLanguage` | method | 1 | 8 | `0x1407C6910` | 0xe |
| `SetTimescaleActionDifficultyFactor` | method |  |  | `0x1407CB090` | 0xd |
| `SetTimescaleActionDifficultyMinLength` | method |  |  | `0x1407CB280` | 0xd |
| `SetUserMasterVolume` | method |  |  | `0x1407BD630` | 0xd |
| `SetUserMusicVolume` | method |  |  | `0x1407BD630` | 0xd |
| `SetUserSoundVolume` | method |  |  | `0x1407BD630` | 0xd |
| `SetUserVoiceVolume` | method |  |  | `0x1407BD630` | 0xd |
| `StopAllSequence` | method |  |  | `0x1407C8840` |  |
| `StopAllSounds` | method |  |  | `0x1407C7FE0` |  |
| `SwitchPauseGame` | method |  |  | `0x1407C23D0` |  |
| `TrophyResetProtection` | method |  |  | `0x1407C7B10` |  |
| `UnactivateInterfaces` | method |  |  | `0x140131250` |  |
| `UnloadCurrentAddon` | method |  |  | `0x1407C84B0` |  |
| `UnlockFrameRate` | method | 0 | 4 | `0x1407C3490` |  |
| `WorldSetEntitiesCapsuleUpdateEnabled` | method |  |  | `0x1407C12E0` | 0xb |
| `BeyondLockSettings` | property |  |  |  | 0xd;0xfda;0xe;0xb |
| `BuyContent` | property |  |  |  | 0x10 |
| `EnableWorldThread` | property |  |  |  | 0xb |
| `GetNbrActiveMpars` | property |  |  |  | 0xe |
| `GetNbrWaitingTrophies` | property |  |  |  | 0xe |
| `LoadAddon` | property |  |  |  | 0x10 |
| `OnNextSceneRequested` | property |  |  |  | 0x10 |
| `OnSceneInit` | property |  |  |  | 0x10 |
| `OnSceneScriptRun` | property |  |  |  | 0x10;0xb |
| `OnStoryboardSceneRun` | property |  |  |  | 0xb |
| `PrefetchIntersceneVideo` | property |  |  |  | 0x10 |
| `RegisterCustomFootEventNames` | property |  |  |  | 0x10 |
| `RegisterFootEventIgnoreTag` | property |  |  |  | 0x10 |
| `SetFilterMessage` | property |  |  |  | 0xb |
| `SetPauseMode` | property |  |  |  | 0xe |
| `SetWorldRunningContainersCount` | property |  |  |  | 0xe |
| `TrophyUnlock` | property |  |  |  | 0xe |

### MOTEUR_3D (0x07D0, registrar `0x140192430`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddIhmElement` | method |  |  | `0x140194700` | 0x830 |
| `AddRenderClothPatch` | method |  |  | `0x140199010` | 0x10 |
| `AddRenderHideFilter` | method |  |  | `0x140198B90` | 0x10 |
| `AddRenderOptionPatch` | method |  |  | `0x1401991C0` | 0x10 |
| `AddRenderPass` | method |  |  | `0x140197230` | 0x10 |
| `AddRenderShowFilter` | method |  |  | `0x140198710` | 0x10 |
| `AddSceneGraph` | method |  |  | `0x1401952D0` | 0x7d5 |
| `BakeIgnoreIBLs` | method |  |  | `0x14019F100` | 0xb |
| `BakeUseSelection` | method |  |  | `0x14019F060` | 0xb |
| `CameraRecordOnly` | method |  |  | `0x140199A80` | 0xb |
| `CopyToCache` | method |  |  | `0x14019BF60` | 0x1 |
| `EnableCameraRecord` | method |  |  | `0x140199950` | 0xb |
| `EnableMeshStreaming` | method | 1 | 33 | `0x14019CFD0` | 0x3;0xb |
| `EnableMeshStreamingGlobal` | method |  |  | `0x14019D1F0` | 0xb |
| `EnableTextureStreaming` | method |  |  | `0x14019DAB0` | 0xb |
| `EndRender` | method |  |  | `0x140199480` |  |
| `ExitAfterBake` | method |  |  | `0x14019F1A0` | 0xb |
| `ForceHighDef` | method | 1 | 178 | `0x14019C810` | 0x3;0xb |
| `ForceLowDef` | method |  |  | `0x14019C620` | 0x3;0xb |
| `FreezeStreaming` | method |  |  | `0x14019D350` | 0x3;0xb |
| `GetDirectionalLightShadowDistance` | method |  |  | `0x14019E810` | 0xd |
| `GetPointLightShadowDistance` | method |  |  | `0x14019ECB0` | 0xd |
| `GetProjectorLightShadowDistance` | method |  |  | `0x14019EF00` | 0xd |
| `GetRootEntityFromCatalog` | method |  |  | `0x14019E510` | 0x3;0x7d6 |
| `GetSpotLightShadowDistance` | method |  |  | `0x14019EA60` | 0xd |
| `LoadGraphic` | method |  |  | `0x14019C0A0` | 0x3 |
| `LoadSceneZoneGraphic` | method |  |  | `0x14019C360` | 0x87e |
| `MessageBox` | method |  |  | `0x140197960` | 0x10 |
| `PauseStreaming` | method |  |  | `0x140199730` | 0xb |
| `RemoveIhmElement` | method |  |  | `0x1401948A0` | 0x830 |
| `RemoveSceneGraph` | method |  |  | `0x140194A70` | 0x7d5 |
| `ResetRenderTAA` | method |  |  | `0x140197830` |  |
| `ResetTextureStreamingPenality` | method |  |  | `0x14019CDA0` |  |
| `SetAAMode` | method |  |  | `0x1401976C0` | 0x10 |
| `SetCurrentSceneGlobals` | method |  |  | `0x140194BF0` | 0x89a |
| `SetDirectionalLightShadowDistance` | method |  |  | `0x14019E720` | 0xd |
| `SetFirstFrameNumber` | method |  |  | `0x140196E50` | 0xe |
| `SetFogColor` | method |  |  | `0x140194E30` | 0xd |
| `SetFogDensity` | method |  |  | `0x1401951F0` | 0xd |
| `SetFogFar` | method |  |  | `0x140194F50` | 0xd |
| `SetFogHeightDensity` | method |  |  | `0x140195110` | 0xd |
| `SetFogHeightOffset` | method |  |  | `0x140195030` | 0xd |
| `SetFogNear` | method |  |  | `0x140194F50` | 0xd |
| `SetFogType` | method |  |  | `0x140194D50` | 0xe |
| `SetFramePadding` | method |  |  | `0x1401970E0` | 0xe |
| `SetIncrementalFrameNumbering` | method |  |  | `0x140196FB0` |  |
| `SetMotionBlurNbFrames` | method |  |  | `0x140199800` | 0xe |
| `SetMovieToRender` | method |  |  | `0x1401963E0` | 0x10 |
| `SetPointLightShadowDistance` | method |  |  | `0x14019EBC0` | 0xd |
| `SetProjectorLightShadowDistance` | method |  |  | `0x14019EE10` | 0xd |
| `SetRainSpeedRatio` | method |  |  | `0x140195560` | 0xd |
| `SetRenderAA` | method |  |  | `0x140197510` | 0x10 |
| `SetRenderAAJitter` | method |  |  | `0x140197C40` | 0xd |
| `SetRenderAAScale` | method |  |  | `0x140197AD0` | 0xd |
| `SetRenderBokeh` | method |  |  | `0x140198100` | 0x10;0xd |
| `SetRenderCaptureRate` | method |  |  | `0x140199BB0` | 0xe |
| `SetRenderDeterministic` | method |  |  | `0x140198610` |  |
| `SetRenderDirectoryPath` | method |  |  | `0x1401959D0` | 0x10 |
| `SetRenderEXRCompression` | method |  |  | `0x1401983B0` | 0x10 |
| `SetRenderFastRun` | method |  |  | `0x1401984E0` |  |
| `SetRenderFileNameConvention` | method |  |  | `0x140195BA0` | 0x10 |
| `SetRenderFrames` | method |  |  | `0x140196CB0` | 0x10 |
| `SetRenderLensDistortion` | method |  |  | `0x140197F30` | 0xd |
| `SetRenderLensRadius` | method |  |  | `0x140197DB0` | 0xd |
| `SetRenderMaxFrame` | method |  |  | `0x1401967F0` | 0xe |
| `SetRenderMultiplier` | method |  |  | `0x140195F20` | 0xe |
| `SetRenderPassNoAlpha` | method |  |  | `0x1401973E0` |  |
| `SetRenderRange` | method |  |  | `0x140196950` | 0xe |
| `SetRenderResolution` | method |  |  | `0x140195D40` | 0xe |
| `SetRenderScene` | method |  |  | `0x140196070` | 0x10 |
| `SetRenderSlowDownFactor` | method |  |  | `0x140199D00` | 0xe |
| `SetRenderStep` | method |  |  | `0x140196B40` | 0xe |
| `SetSSRReflectShader` | method |  |  | `0x140195650` | 0x10 |
| `SetSceneTime` | method |  |  | `0x14019CDF0` | 0xe;0xd |
| `SetSequenceToRender` | method |  |  | `0x140196220` | 0x10 |
| `SetShotsToRender` | method |  |  | `0x1401965A0` | 0x10 |
| `SetSpotLightShadowDistance` | method |  |  | `0x14019E970` | 0xd |
| `SetTextureStreamingBias` | method | 1 | 222 | `0x14019D5B0` | 0x3;0xe |
| `SetTextureStreamingPenality` | method |  |  | `0x14019CC90` | 0xd |
| `SetUnitTestEnv` | method |  |  | `0x1401958E0` | 0xb |
| `SetVisualSpeedRatio` | method |  |  | `0x140195480` | 0xd |
| `SetVrMode` | method |  |  | `0x14019F240` | 0xe |
| `StartRender` | method |  |  | `0x140199370` |  |
| `StreamingActivateSwitchLowResolution` | method |  |  | `0x14019CAD0` | 0xb |
| `StreamingGetSwitchLowResolution` | method |  |  | `0x14019CBA0` | 0xb |
| `StreamingLowResolution` | method |  |  | `0x14019CA00` | 0xb |
| `ToggleCloseUpShadow` | method |  |  | `0x140199660` | 0xb |
| `TogglePauseRender` | method |  |  | `0x140199570` | 0xb |
| `UnloadGraphic` | method |  |  | `0x14019C200` | 0x3 |
| `UnloadSceneZoneGraphic` | method |  |  | `0x14019C4C0` | 0x87e |
| `DumpMemoryStatsBin` | property |  |  |  | 0x10 |

### CHARACTER (0x0FA6, registrar `0x140749A00`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ActivateFootLock` | method | 1 | 118 | `0x14074EA60` | 0xb |
| `ActivateWatch` | method | 1 | 61 | `0x14074F800` | 0xb |
| `ActivateWatchEx` | method | 2 | 2 | `0x140755690` | 0xb;0xd |
| `ActivateWatchWithParams` | method | 5 | 114 | `0x14074E790` | 0xb;0xd |
| `AddDefaultGMKGameplayMappings` | method |  |  | `0x1407522E0` |  |
| `AttachCharacterToBodyNode` | method |  |  | `0x140750630` | 0xe;0xfa6 |
| `AttachCharacterToBone` | method |  |  | `0x140750B40` | 0x10;0xfa6 |
| `AttachCharacterToBoneDontKeepMatrix` | method |  |  | `0x140750E10` | 0x10;0xfa6 |
| `AttachObjectToBodyNode` | method |  |  | `0x1407503F0` | 0xe;0xfa5 |
| `AttachObjectToBodyNodeDontKeepMatrix` | method |  |  | `0x1407513B0` | 0xe;0xfa5 |
| `AttachObjectToBone` | method |  |  | `0x140750870` | 0x10;0xfa5 |
| `AttachObjectToBoneDontKeepMatrix` | method |  |  | `0x1407510E0` | 0x10;0xfa5 |
| `CheckIfAnimFitNavMesh` | method |  |  | `0x14074EEE0` | 0x7f1;0xb |
| `ClearGameplayMapping` | method |  |  | `0x140752480` |  |
| `ClosestFrame_Add` | method |  |  | `0x1407580F0` | 0x7f1;0xd |
| `ClosestFrame_Init` | method |  |  | `0x140757A70` | 0xe |
| `ClosestFrame_Play` | method |  |  | `0x1407583B0` | 0xe |
| `CreateGMK` | method |  |  | `0x14074E1B0` |  |
| `DetachCharacter` | method |  |  | `0x140755E60` | 0xfa6 |
| `DetachObjectFromBodyNode` | method |  |  | `0x1407515F0` | 0xfa5 |
| `EnableCreatureIK` | method |  |  | `0x14074F1E0` | 0xb |
| `EnableDisplayPosition` | method |  |  | `0x140758EF0` | 0xb |
| `EnableTemporalMovieAnalysis` | method | 1 | 224 | `0x140758F30` | 0xb |
| `GetAliveSkeleton` | method |  |  | `0x14074FC10` | 0x7dd |
| `GetCatalog` | method | 0 | 24 | `0x1407532F0` | 0x3 |
| `GetCurrentGMKMovement` | method |  |  | `0x14074F100` | 0x10 |
| `GetDiversityA` | method |  |  | `0x140754810` | 0xe |
| `GetDiversityB` | method |  |  | `0x1407544B0` | 0xe |
| `GetDiversityG` | method |  |  | `0x140754150` | 0xe |
| `GetDiversityMode` | method |  |  | `0x140753AC0` | 0xe |
| `GetDiversityR` | method |  |  | `0x140753E00` | 0xe |
| `GetGMKAnimDatabase` | method |  |  | `0x14074D760` | 0x108a |
| `GetGMKMovementGraph` | method |  |  | `0x14074DBF0` | 0x1091 |
| `Init` | method | 0 | 10 | `0x140750030` |  |
| `IsScriptWatchActive` | method |  |  | `0x140759150` | 0xb |
| `ResetExpressionStaticVar` | method |  |  | `0x140755470` |  |
| `SetAnimGravity` | method |  |  | `0x14074ECD0` | 0x19 |
| `SetBoneHidden` | method |  |  | `0x140758A80` | 0x10;0xb |
| `SetCatalog` | method |  |  | `0x140752B20` |  |
| `SetCatalogAttrib` | method |  |  | `0x1407534A0` | 0x3 |
| `SetCatalogId` | method |  |  | `0x140752C70` | 0xe |
| `SetDiversityA` | method |  |  | `0x140754690` | 0xe |
| `SetDiversityB` | method |  |  | `0x140754330` | 0xe |
| `SetDiversityG` | method |  |  | `0x140753FD0` | 0xe |
| `SetDiversityR` | method | 1 | 10 | `0x140753C80` | 0xe |
| `SetGMKAnimDatabase` | method |  |  | `0x14074D580` | 0x108a |
| `SetGMKContext` | method | 1 | 1 | `0x14074E360` | 0x10 |
| `SetGMKMovementGraph` | method |  |  | `0x14074D990` | 0x1091 |
| `SetGMKSpeed` | method | 1 | 18 | `0x14074FA10` | 0xd |
| `SetHeadBoneIndex` | method |  |  | `0x14074FE60` | 0xe |
| `SetIkPropertyValue` | method |  |  | `0x14074F3F0` | 0x10;0xd |
| `SetLodDistanceFactor` | method | 1 | 1 | `0x140758D50` | 0xd |
| `SetNullCatalog` | method |  |  | `0x140752F30` |  |
| `SetShaderControllerValue` | method | 2 | 198 | `0x140751860` | 0x10;0xd |
| `SetSmoothNodeFilterPosition` | method |  |  | `0x140759740` | 0xd |
| `SetSmoothNodeFilterSpeed` | method |  |  | `0x140759540` | 0xd |
| `SetSmoothNodeRadius` | method |  |  | `0x140759340` | 0xd |
| `SetUseSceneZone` | method |  |  | `0x140754C40` | 0xb |
| `SetWatchChestInfluence` | method | 2 | 44 | `0x140757690` | 0xd |
| `SetWatchSourceWait` | method | 3 | 100 | `0x140755BE0` | 0xd |
| `SetWatchTargetDistanceXZ` | method |  |  | `0x1407550F0` | 0xb |
| `SetWatchTargetRaycast` | method | 1 | 83 | `0x140756960` | 0xb |
| `SetWatchTargetWait` | method | 2 | 102 | `0x1407562C0` | 0xd |
| `SetWatchVelocityFactor` | method |  |  | `0x1407558D0` | 0xd |
| `StayOnGround` | method |  |  | `0x1407588E0` |  |
| `StopWatchAddress` | method |  |  | `0x140756CE0` | 0xfe8 |
| `StopWatchAllTargets` | method | 0 | 37 | `0x14074E5B0` |  |
| `StopWatchEntity` | method |  |  | `0x1407572E0` | 0xfda |
| `StretchSteps` | method |  |  | `0x1407549F0` | 0xd;0xb |
| `TriggerStairs` | method |  |  | `0x140758EF0` | 0xb |
| `TriggerTextureStreaming` | method |  |  | `0x1407560D0` | 0xfa6;0xb |
| `UnsetCatalog` | method | 0 | 47 | `0x140753110` |  |
| `WatchAddress` | method |  |  | `0x1407528A0` | 0xfe8 |
| `WatchAddressWithParams` | method | 8 | 4 | `0x140756590` | 0xfe8;0xb;0xd |
| `WatchAnotherTarget` | method |  |  | `0x14074F630` |  |
| `WatchEntity` | method |  |  | `0x140752620` | 0xfda |
| `WatchEntityWithParams` | method | 8 | 1020 | `0x140756F10` | 0xfda;0xb;0xd |
| `AddGMKFakeAIAbsoluteAnimation` | property |  |  |  | 0x7f1 |
| `EnableAutomaticWatch` | property |  |  |  | 0xb |
| `EnableCoverZoneSelector` | property |  |  |  | 0xb |
| `EnablePasserBy` | property |  |  |  | 0xb |
| `EnableWatchAnticipation` | property |  |  |  | 0xb |
| `ForceGMKMovement` | property |  |  |  | 0x10 |
| `ForceGMKNamedContext` | property |  |  |  | 0x10 |
| `HoldCreatureIKState` | property |  |  |  | 0xb |
| `IgnoreResetHead` | property |  |  |  | 0xb |
| `PushCoverZoneSelectorSequence` | property |  |  |  | 0x10c0;0xe |
| `ResetAllGMKContextAliasValue` | property |  |  |  | 0x10 |
| `SetDiversityMode` | property |  |  |  | 0xe |
| `SetFieldPosition` | property |  |  |  | 0x10;0xd |
| `SetFieldRadius` | property |  |  |  | 0x10;0xd |
| `SetFieldStrength` | property |  |  |  | 0x10;0xd |
| `SetGMKAddressOffset` | property |  |  |  | 0xfe8 |
| `SetGMKAllowAttitude` | property |  |  |  | 0xb |
| `SetGMKContextAddressOffset` | property |  |  |  | 0xfe8;0x10 |
| `SetGMKContextAliasValue` | property |  |  |  | 0x10 |
| `SetGMKShowDebugPuppeteer` | property |  |  |  | 0xb |
| `SetGMKTranslationOffset` | property |  |  |  | 0x19;0x10 |
| `SetGMKUseLegsIK` | property |  |  |  | 0xb |
| `SetMKUpdateLimitBone` | property |  |  |  | 0x10;0xb |
| `SetType` | property |  |  |  | 0xe |
| `SetupHeadRotateAniMo` | property |  |  |  | 0xd |
| `UseRestrictedHead` | property |  |  |  | 0xb |
| `WatchEntityImperative` | property |  |  |  | 0xfda;0xd;0xb |

### COM_ATTRIBUTE_CONTAINER_ABC (0x0026, registrar `0x140568AC0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x140573E60` |  |
| `FindAngle3D` | method |  |  | `0x1405756A0` | 0x12;0xe |
| `FindBool` | method |  |  | `0x140574C50` | 0xb;0xe |
| `FindCI` | method |  |  | `0x140575CB0` | 0x1;0xe |
| `FindColor` | method |  |  | `0x1405758C0` | 0x13;0xe |
| `FindColorFloat` | method |  |  | `0x140575AC0` | 0x14;0xe |
| `FindFloat` | method |  |  | `0x140574860` | 0xd;0xe |
| `FindInt` | method |  |  | `0x140574A60` | 0xe |
| `FindPoint2D` | method |  |  | `0x1405754A0` | 0x15;0xe |
| `FindQuaternion` | method |  |  | `0x140575080` | 0x17;0xe |
| `FindString` | method |  |  | `0x140574E60` | 0x10;0xe |
| `FindVector` | method |  |  | `0x140575280` | 0x19;0xe |
| `GetAngle` | method |  |  | `0x140571BC0` | 0xe;0x12 |
| `GetBool` | method |  |  | `0x140571090` | 0xe;0xb |
| `GetCI` | method |  |  | `0x140572280` | 0xe;0x1 |
| `GetColor` | method |  |  | `0x140571E00` | 0xe;0x13 |
| `GetColorF` | method |  |  | `0x140572030` | 0xe;0x14 |
| `GetFloat` | method |  |  | `0x140570C20` | 0xe;0xd |
| `GetInt` | method |  |  | `0x140570E60` | 0xe |
| `GetManagedType` | method |  |  | `0x140574610` | 0xe |
| `GetNbrElements` | method |  |  | `0x140574020` |  |
| `GetPoint` | method |  |  | `0x1405719A0` | 0xe;0x15 |
| `GetQuat` | method |  |  | `0x140571520` | 0xe;0x17 |
| `GetString` | method |  |  | `0x1405712C0` | 0xe;0x10 |
| `GetVector` | method |  |  | `0x140571760` | 0xe;0x19 |
| `InsertAngle` | method |  |  | `0x14056E720` | 0xe;0x12 |
| `InsertBool` | method |  |  | `0x14056DB20` | 0xe;0xb |
| `InsertCI` | method |  |  | `0x14056EE20` | 0xe;0x1 |
| `InsertColor` | method |  |  | `0x14056E980` | 0xe;0x13 |
| `InsertColorF` | method |  |  | `0x14056EBE0` | 0xe;0x14 |
| `InsertFloat` | method |  |  | `0x14056D660` | 0xe;0xd |
| `InsertInt` | method |  |  | `0x14056D8C0` | 0xe |
| `InsertPoint` | method |  |  | `0x14056E4C0` | 0xe;0x15 |
| `InsertQuat` | method |  |  | `0x14056E010` | 0xe;0x17 |
| `InsertString` | method |  |  | `0x14056DD90` | 0xe;0x10 |
| `InsertVector` | method |  |  | `0x14056E260` | 0xe;0x19 |
| `PushAngle` | method |  |  | `0x14056CCD0` |  |
| `PushBool` | method |  |  | `0x14056C1C0` |  |
| `PushCI` | method |  |  | `0x14056D330` |  |
| `PushColor` | method |  |  | `0x14056CF00` |  |
| `PushColorF` | method |  |  | `0x14056D120` |  |
| `PushFloat` | method |  |  | `0x14056BD80` |  |
| `PushInt` | method |  |  | `0x14056BFA0` |  |
| `PushPoint` | method |  |  | `0x14056CAB0` |  |
| `PushQuat` | method |  |  | `0x14056C650` |  |
| `PushString` | method |  |  | `0x14056C400` |  |
| `PushVector` | method |  |  | `0x14056C870` |  |
| `Remove` | method |  |  | `0x140573C70` |  |
| `RemoveEntriesAngle` | method |  |  | `0x1405733E0` | 0x12 |
| `RemoveEntriesBool` | method |  |  | `0x140572940` | 0xb |
| `RemoveEntriesCI` | method |  |  | `0x140573A10` | 0x1 |
| `RemoveEntriesColor` | method |  |  | `0x140573600` | 0x13 |
| `RemoveEntriesColorF` | method |  |  | `0x140573820` | 0x14 |
| `RemoveEntriesFloat` | method |  |  | `0x140572520` | 0xd |
| `RemoveEntriesInt` | method |  |  | `0x140572730` | 0xe |
| `RemoveEntriesPoint` | method |  |  | `0x1405731C0` | 0x15 |
| `RemoveEntriesQuat` | method |  |  | `0x140572DA0` | 0x17 |
| `RemoveEntriesString` | method |  |  | `0x140572B60` | 0x10 |
| `RemoveEntriesVector` | method |  |  | `0x140572FA0` | 0x19 |
| `SetAngle` | method |  |  | `0x140570220` | 0xe;0x12 |
| `SetBool` | method |  |  | `0x14056F5E0` | 0xe;0xb |
| `SetCI` | method |  |  | `0x140570920` | 0xe;0x1 |
| `SetColor` | method |  |  | `0x140570490` | 0xe;0x13 |
| `SetColorF` | method |  |  | `0x1405706E0` | 0xe;0x14 |
| `SetFloat` | method |  |  | `0x14056F120` | 0xe;0xd |
| `SetInt` | method |  |  | `0x14056F380` | 0xe |
| `SetManagedType` | method |  |  | `0x140574430` | 0xe |
| `SetPoint` | method |  |  | `0x14056FFC0` | 0xe;0x15 |
| `SetQuat` | method |  |  | `0x14056FAF0` | 0xe;0x17 |
| `SetString` | method |  |  | `0x14056F860` | 0xe;0x10 |
| `SetVector` | method |  |  | `0x14056FD50` | 0xe;0x19 |

### KERNEL (0x03E8, registrar `0x140695220`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ActivateSteamOverlayToStore` | method |  |  | `0x140699F60` | 0xe |
| `AddIdx` | method |  |  | `0x140696F40` | 0x10 |
| `AreDataLoading` | method |  |  | `0x140698420` | 0xb |
| `EnableLiveStreaming` | method |  |  | `0x140697B00` | 0xb |
| `GetBoundFPS` | method |  |  | `0x140698680` | 0xd |
| `GetCursorMode` | method |  |  | `0x140699C10` | 0xe |
| `GetDeltaTime` | method |  |  | `0x140698030` | 0xd |
| `GetDemoGameplayTimeout` | method |  |  | `0x140698620` | 0xd |
| `GetDemoInactivityTimeout` | method |  |  | `0x1406985D0` | 0xd |
| `GetDemoLanguage` | method |  |  | `0x140698450` | 0xe |
| `GetDemoMode` | method |  |  | `0x1406984A0` | 0xb |
| `GetIniKeyAsInt` | method |  |  | `0x1406977E0` | 0x10;0xe |
| `GetIniKeyAsString` | method |  |  | `0x140697540` | 0x10 |
| `GetJapanBuild` | method |  |  | `0x140698BA0` | 0xb |
| `GetLanguage` | method |  |  | `0x1406982A0` | 0xe;0x10 |
| `GetMenuLangSet` | method |  |  | `0x140698E00` |  |
| `GetNbrLanguages` | method |  |  | `0x140698240` | 0xe |
| `GetNbrSupportedLanguages` | method |  |  | `0x140698380` | 0xe |
| `GetNeedInvertCrossAndCircle` | method |  |  | `0x140699470` | 0xb |
| `GetRatingLevel` | method |  |  | `0x140699000` | 0xe |
| `GetServiceID` | method |  |  | `0x1406992C0` | 0x10 |
| `GetSupportedLanguage` | method |  |  | `0x140698390` | 0xe;0x10 |
| `GetTitleID` | method |  |  | `0x140699110` | 0x10 |
| `IsCursorShowed` | method |  |  | `0x140698120` | 0xb |
| `IsFileExists` | method |  |  | `0x140699550` | 0x10;0xb |
| `IsIniKeyExists` | method |  |  | `0x140697A20` | 0x10;0xb |
| `IsSpecialEdition` | method |  |  | `0x1406996C0` |  |
| `IsUSMode` | method |  |  | `0x140537A10` | 0xb |
| `ListUsedBigfiles` | method |  |  | `0x1406997A0` | 0x10 |
| `LoadPlugin` | method |  |  | `0x140697BA0` | 0x10;0xb |
| `OpenURL` | method |  |  | `0x140699DF0` | 0x10 |
| `Reboot` | method |  |  | `0x140696E50` |  |
| `ReloadAdditionalDatabase` | method |  |  | `0x140698CB0` |  |
| `ReloadAllAdditionalDatabase` | method |  |  | `0x140698CD0` |  |
| `SetBoundFPS` | method |  |  | `0x140698670` | 0xd |
| `SetCursorMode` | method |  |  | `0x140699B20` | 0xe |
| `SetDefaultRenderAPI` | method |  |  | `0x140698020` | 0xe |
| `SetJapanBuild` | method |  |  | `0x140698A70` | 0xb |
| `SetPanningRule` | method |  |  | `0x140699CF0` | 0xe |
| `SetRatingLevel` | method |  |  | `0x140698EE0` | 0xe |
| `SetSteamRichPresence` | method |  |  | `0x14069A060` | 0x10 |
| `SetTimeScale` | method |  |  | `0x140698CF0` | 0xd |
| `ShowCursor` | method |  |  | `0x140698040` | 0xb |
| `SpawnBinary` | method |  |  | `0x1406988A0` | 0x10 |
| `StringStartWith` | method |  |  | `0x1406998E0` | 0x10;0xb |
| `DumpComInstances` | property |  |  |  | 0x10 |
| `DumpMemInfo` | property |  |  |  | 0x10 |
| `DumpMemory` | property |  |  |  | 0x10 |
| `EnableForceLoadMsg` | property |  |  |  | 0xb |
| `EnableGetObjectMsg` | property |  |  |  | 0xb |
| `GetCursorPos` | property |  |  |  | 0xe |
| `GetDatabankFormat` | property |  |  |  | 0x10 |
| `ParseCommand` | property |  |  |  | 0x10;0xb |
| `ParseCommandFile` | property |  |  |  | 0x10 |
| `PrintInFile` | property |  |  |  | 0x10 |
| `QuitDemo` | property |  |  |  | 0xe |
| `SetCursorPos` | property |  |  |  | 0xe |

### GC_VARIABLE_CONTAINER (no class id, registrar `0x1404EA7D0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddVariableBool` | method |  |  | `0x1404DA550` |  |
| `AddVariableComInstance` | method |  |  | `0x1404DA590` |  |
| `AddVariableFloat` | method |  |  | `0x1404DA570` |  |
| `AddVariableGameObject` | method |  |  | `0x1404DA5A0` |  |
| `AddVariableInt` | method |  |  | `0x1404DA560` |  |
| `AddVariableString` | method |  |  | `0x1404DA580` |  |
| `AddVariableVector4` | method |  |  | `0x1404DA5B0` |  |
| `BloubiBoulgMyFlowChartsForMultiCheckpoint` | method |  |  | `0x1404DABD0` |  |
| `DumpFlowCharts` | method |  |  | `0x1404DABB0` |  |
| `Duplicate` | method |  |  | `0x1404DAC80` |  |
| `FlowChartsCheckFirstRun` | method |  |  | `0x1404DABC0` |  |
| `GetVariableBool` | method | 1 | 81 | `0x1404DA670` |  |
| `GetVariableComInstance` | method |  |  | `0x1404DA6B0` |  |
| `GetVariableFloat` | method | 1 | 15 | `0x1404DA690` |  |
| `GetVariableGameObject` | method |  |  | `0x1404DA6C0` |  |
| `GetVariableInt` | method | 1 | 21 | `0x1404DA680` |  |
| `GetVariableString` | method | 1 | 1 | `0x1404DA6A0` |  |
| `GetVariableVector4` | method |  |  | `0x1404DA6D0` |  |
| `GetVariableVector4X` | method |  |  | `0x1404DA6E0` |  |
| `GetVariableVector4Y` | method |  |  | `0x1404DA6F0` |  |
| `GetVariableVector4Z` | method |  |  | `0x1404DA700` |  |
| `HasVariable` | method | 1 | 1 | `0x1404DA620` |  |
| `OutputVariables` | method |  |  | `0x140139FE0` |  |
| `RemoveVariable` | method |  |  | `0x1404DA5C0` |  |
| `Reset` | method |  |  | `0x1404DABE0` |  |
| `ResetVariable` | method |  |  | `0x1404DAC10` |  |
| `SetAllVariableBool` | method |  |  | `0x1404DAA60` |  |
| `SetAllVariableComInstance` | method |  |  | `0x1404DAB90` |  |
| `SetAllVariableFloat` | method |  |  | `0x1404DAB20` |  |
| `SetAllVariableGameObject` | method |  |  | `0x1404DABA0` |  |
| `SetAllVariableInt` | method |  |  | `0x1404DAAC0` |  |
| `SetAllVariableString` | method |  |  | `0x1404DAB80` |  |
| `SetVariableBool` | method | 2 | 204 | `0x1404DA710` |  |
| `SetVariableComInstance` | method |  |  | `0x1404DA890` |  |
| `SetVariableFloat` | method | 2 | 90 | `0x1404DA7D0` |  |
| `SetVariableGameObject` | method |  |  | `0x1404DA8A0` |  |
| `SetVariableInt` | method | 2 | 19 | `0x1404DA770` |  |
| `SetVariableString` | method |  |  | `0x1404DA830` |  |
| `SetVariableVector4` | method |  |  | `0x1404DA8B0` |  |
| `SetVariableVector4X` | method |  |  | `0x1404DA910` |  |
| `SetVariableVector4Y` | method |  |  | `0x1404DA980` |  |
| `SetVariableVector4Z` | method |  |  | `0x1404DA9F0` |  |
| `Synchronize` | method |  |  | `0x1404DAC90` |  |

### COM_SOUND_MANAGER (0x1242, registrar `0x1409EE230`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `CustomizeBusMixing` | method |  |  | `0x1409F26C0` | 0x10;0xd |
| `GetNumChannels` | method |  |  | `0x1409F4CB0` | 0xe |
| `LoadBank` | method |  |  | `0x1409EF8D0` | 0x3fe |
| `PauseAllIncomingEvents` | method |  |  | `0x1409F5480` |  |
| `PauseAllPlayingEvents` | method |  |  | `0x1409F5350` | 0xd;0xe |
| `PostEventFromPosition_OnAddress` | method |  |  | `0x1409F0790` | 0x3ff;0xfe8;0xd;0xe |
| `PostEventFromPosition_OnScriptEntity` | method |  |  | `0x1409F04C0` | 0x3ff;0xfda;0xd;0xe |
| `PostEventFromPosition_OnSoundComponent` | method |  |  | `0x1409F0200` | 0x3ff;0x3fd;0xd;0xe |
| `PostEventWithSoundData_OnSoundComponent` | method |  |  | `0x1409F0A50` | 0x407;0x409;0x3fd;0xd;0xe |
| `PostEvent_OnAddress` | method |  |  | `0x1409EFF70` | 0x3ff;0xfe8;0xe |
| `PostEvent_OnScriptEntity` | method |  |  | `0x1409EFCE0` | 0x3ff;0xfda;0xe |
| `PostEvent_OnSoundComponent` | method |  |  | `0x1409EFA60` | 0x3ff;0x3fd;0xe |
| `PostTrigger_OnAddress` | method |  |  | `0x1409F2E90` | 0x404;0xfe8 |
| `PostTrigger_OnScriptEntity` | method |  |  | `0x1409F2C10` | 0x404;0xfda |
| `PostTrigger_OnSoundComponent` | method |  |  | `0x1409F29A0` | 0x404;0x3fd |
| `RegisterGameObjectVariableAsGlobalRTPC` | method |  |  | `0x1409F3EC0` | 0x401;0x3b;0x10 |
| `RegisterGameObjectVariableAsRTPC` | method |  |  | `0x1409F3B90` | 0x1;0x401;0x3b;0x10 |
| `RegisterScriptEntityVariableAsGlobalRTPC` | method |  |  | `0x1409F3900` | 0x401;0xfda;0x10 |
| `RegisterScriptEntityVariableAsRTPC` | method |  |  | `0x1409F3680` | 0x401;0xfda;0x10 |
| `RegisterVariableAsGlobalRTPC` | method |  |  | `0x1409F33F0` | 0x401;0x1;0x10 |
| `RegisterVariableAsRTPC` | method |  |  | `0x1409F3110` | 0x1;0x401;0x10 |
| `ResumeAllEvents` | method |  |  | `0x1409F5550` |  |
| `SetMasteringConfiguration` | method |  |  | `0x1409F25C0` | 0xe |
| `SetPadSpeakerVolume` | method |  |  | `0x1409F28B0` | 0xd |
| `SetRTPC_Global` | method |  |  | `0x1409F1890` | 0x401;0xd |
| `SetRTPC_OnAddress` | method |  |  | `0x1409F15C0` | 0x401;0xd;0xfe8 |
| `SetRTPC_OnScriptEntity` | method |  |  | `0x1409F1150` | 0x401;0xd;0xfda |
| `SetRTPC_OnSoundComponent` | method |  |  | `0x1409F0E80` | 0x401;0xd;0x3fd |
| `SetState` | method |  |  | `0x1409F23E0` | 0x403 |
| `SetSwitch_OnAddress` | method |  |  | `0x1409F2150` | 0x402;0xfe8 |
| `SetSwitch_OnScriptEntity` | method |  |  | `0x1409F1D40` | 0x402;0xfda |
| `SetSwitch_OnSoundComponent` | method |  |  | `0x1409F1AB0` | 0x402;0x3fd |
| `StopAllEvents` | method |  |  | `0x1409F5270` |  |
| `StopEvent` | method |  |  | `0x1409F5110` | 0xe;0xd |
| `UnregisterScriptEntityVariableAsGlobalRTPC` | method |  |  | `0x1409F49E0` | 0x401;0xfda;0x10 |
| `UnregisterScriptEntityVariableAsRTPC` | method |  |  | `0x1409F4760` | 0x401;0xfda;0x10 |
| `UnregisterVariableAsGlobalRTPC` | method |  |  | `0x1409F4490` | 0x401;0x1;0x10 |
| `UnregisterVariableAsRTPC` | method |  |  | `0x1409F41B0` | 0x1;0x401;0x10 |

### AI_MANAGER (0x1084, registrar `0x140C4D440`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddIgnoreWallsZone` | method |  |  | `0x140C50150` | 0xfc5 |
| `AddIgnoreWallsZoneAdv` | method |  |  | `0x140C4FEB0` | 0xfc5;0xb |
| `AddMotionGraphSideStep` | method |  |  | `0x140C51680` | 0x3a98;0xd |
| `AddMotionGraphSideStepEx` | method |  |  | `0x140C519F0` | 0x3a98;0xd |
| `AddVirtualWall` | method |  |  | `0x140C52D00` | 0xfda |
| `BlockSilhouette` | method |  |  | `0x140C4F600` | 0xfda |
| `BlockSilhouetteAuto` | method |  |  | `0x140C4F930` | 0xfda |
| `BlockZone` | method |  |  | `0x140C4EC00` | 0xfc5;0xfe8 |
| `BlockZoneNoAddress` | method |  |  | `0x140C4EE80` | 0xfc5 |
| `BlockZoneWithExeption` | method |  |  | `0x140C4F0D0` | 0xfc5;0xfe8;0xfda |
| `Clear` | method | 0 | 11 | `0x140C4E820` |  |
| `ClipperEnable` | method |  |  | `0x140C50C30` | 0xb |
| `DeclareDynamicEntity` | method |  |  | `0x140C50E40` | 0xfda;0xb |
| `DeclareDynamicEntityWithRadius` | method |  |  | `0x140C51150` | 0xfda;0xd |
| `EnableAvoidAnimation` | method |  |  | `0x140C53420` | 0xfda;0xb |
| `FixAddressInNavMesh` | method |  |  | `0x140C536F0` | 0xfe8;0xd |
| `FixEntityInNavMesh` | method |  |  | `0x140C539E0` | 0xfda;0xd |
| `Initialize` | method |  |  | `0x140C4E9E0` | 0x1078 |
| `RegisterNavMesh` | method |  |  | `0x140C505E0` | 0x36b0 |
| `RemoveIgnoreWallsZone` | method |  |  | `0x140C503A0` | 0xfc5 |
| `RemoveVirtualWall` | method |  |  | `0x140C52F50` | 0xfda |
| `SetDebugFlag` | method |  |  | `0x140C514A0` | 0xe;0xb |
| `SetMotionGraphInfo` | method |  |  | `0x140C51DD0` | 0x3a98;0xd |
| `SetMotionGraphInfoEx` | method |  |  | `0x140C520D0` | 0x3a98;0xd |
| `SetMotionGraphInfoFull` | method |  |  | `0x140C52460` | 0x3a98;0xd |
| `SetNavMeshCost` | method |  |  | `0x140C52A90` | 0xe;0xd |
| `SetNavMeshErrosionOverride` | method |  |  | `0x140C53CC0` | 0xd |
| `SetNominalIntensity` | method |  |  | `0x140C52860` | 0xfda;0xd |
| `SetVirtualWallSize` | method |  |  | `0x140C53190` | 0xfda;0xd |
| `UnblockSilhouette` | method |  |  | `0x140C4FC60` | 0xfda |
| `UnblockZone` | method |  |  | `0x140C4F3C0` | 0xfc5 |
| `UnregisterAllNavMeshes` | method |  |  | `0x140C50A60` |  |
| `UnregisterNavMesh` | method |  |  | `0x140C50820` | 0x36b0 |

### TRAFFIC_MANAGER (0x109F, registrar `0x140CBFA30`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddBusParkingLane` | method | 5 | 1 | `0x140CC4740` | 0xe;0xfe8;0xd |
| `AddCrosswalk` | method |  |  | `0x140CC2E30` | 0xe;0xfe8 |
| `AddCrosswalkEx` | method |  |  | `0x140CC3210` | 0xe;0xfe8 |
| `AddIntersection` | method | 3 | 162 | `0x140CC24F0` | 0xe |
| `AddLane` | method | 4 | 7 | `0x140CC2090` | 0xe;0xfe8;0xd |
| `AddParkingLane` | method | 5 | 2 | `0x140CC42E0` | 0xe;0xfe8;0xd |
| `AddPedestrianSignal` | method |  |  | `0x140CC2A30` | 0xe;0xfe8 |
| `AddRoad` | method |  |  | `0x140CC1780` | 0xe;0xfe8 |
| `AddRoadEx` | method | 6 | 91 | `0x140CC1BF0` | 0xe;0xfe8;0xd |
| `AddTrafficSignal` | method |  |  | `0x140CC2750` | 0xe;0xfe8 |
| `AddVehicle` | method |  |  | `0x140CC14F0` | 0xfe8 |
| `BindSignalsPedestrian` | method | 2 | 10 | `0x140CC3710` | 0xe |
| `BindSignalsPedestrianToTraffic` | method | 2 | 21 | `0x140CC3930` | 0xe |
| `BindSignalsTraffic` | method | 2 | 21 | `0x140CC34F0` | 0xe |
| `Clear` | method | 0 | 11 | `0x140CC1140` |  |
| `Init` | method | 0 | 10 | `0x140CC0F90` |  |
| `SetActive` | method | 1 | 5862 | `0x140CC12F0` | 0xb |
| `SetIntersectionCurveOffset` | method | 5 | 10 | `0x140CC5A80` | 0xe;0xfe8;0xb |
| `SetIntersectionPriority` | method |  |  | `0x140CC4050` | 0xe |
| `SetIntersectionProbability` | method | 3 | 46 | `0x140CC3DF0` | 0xe;0xd |
| `SetParkingLaneAutoFillUp` | method | 3 | 3 | `0x140CC5340` | 0xe;0xb |
| `SetParkingLaneBlendToCenter` | method | 3 | 1 | `0x140CC55B0` | 0xe;0xb |
| `SetParkingLaneParkStyle` | method | 3 | 3 | `0x140CC5820` | 0xe |
| `SetParkingSpaceSideBlocked` | method | 4 | 2 | `0x140CC4D80` | 0xe;0xb |
| `SetParkingSpaceSize` | method | 3 | 3 | `0x140CC4B10` | 0xe;0xd |
| `SetParkingSpaceTypeRestriction` | method | 3 | 2 | `0x140CC5020` | 0xe;0x10 |
| `SetRoadSpawnPriority` | method | 2 | 8 | `0x140CC5E10` | 0xe |
| `SetRoadVehicleTypeBan` | method | 2 | 47 | `0x140CC6070` | 0xe;0x10 |
| `SetTrafficSignalType` | method | 2 | 9 | `0x140CC3B50` | 0xe |
| `TogglePedestrianSignal` | method |  |  | `0x140CC65D0` | 0xe;0xb |
| `ToggleTrafficSignal` | method |  |  | `0x140CC6350` | 0xe;0xb |

### THOUGHT_LIST (0x123C, registrar `0x140B51A30`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Add` | method |  |  | `0x140B52A40` | 0x10;0xfeb |
| `Clear` | method | 0 | 11 | `0x140B53160` |  |
| `Enable` | method |  |  | `0x140B53310` | 0xb |
| `EnableDebugDisplay` | method |  |  | `0x140B53810` | 0xb |
| `GetBreakOuts` | method |  |  | `0x140B544F0` | 0xb |
| `GetEphemeralVisibility` | method |  |  | `0x140B53F00` | 0xb |
| `GetNotifiedObjectiveState` | method |  |  | `0x140B557D0` | 0x10;0xe |
| `GetNotifiedTaskState` | method |  |  | `0x140B56C60` | 0x10;0xe |
| `GetObjectiveState` | method |  |  | `0x140B55590` | 0x10;0xe |
| `GetPersistentVisibility` | method |  |  | `0x140B53B00` | 0xb |
| `GetTaskState` | method |  |  | `0x140B569C0` | 0x10;0xe |
| `IsAdded` | method |  |  | `0x140B52F20` | 0x10;0xb |
| `Remove` | method |  |  | `0x140B52CD0` | 0x10 |
| `RespawnAllBreakOuts` | method |  |  | `0x140B54880` |  |
| `SetBreakOuts` | method |  |  | `0x140B542E0` | 0xb |
| `SetConfig` | method |  |  | `0x140B52810` | 0xfec |
| `SetDebugHide` | method |  |  | `0x140B540E0` | 0xb |
| `SetEphemeralVisibility` | method |  |  | `0x140B53CE0` | 0xb |
| `SetMode` | method |  |  | `0x140B53550` | 0xe |
| `SetObjectivePriority` | method |  |  | `0x140B55CF0` | 0x10;0xe;0xb |
| `SetObjectiveState` | method |  |  | `0x140B552D0` | 0x10;0xe;0xb |
| `SetPersistentVisibility` | method |  |  | `0x140B538E0` | 0xb |
| `SetTaskState` | method |  |  | `0x140B55A30` | 0x10;0xe |
| `SetTaskState2` | method |  |  | `0x140B55FB0` | 0x10;0xe;0xb |
| `SetTaskText` | method |  |  | `0x140B562C0` | 0x10;0xe |
| `SetTaskText2` | method |  |  | `0x140B56620` | 0x10;0xe;0xb |
| `SetThoughtVariableBool` | method |  |  | `0x140B54A30` | 0x10;0xb |
| `SetThoughtVariableFloat` | method |  |  | `0x140B54FF0` | 0x10;0xd |
| `SetThoughtVariableInt` | method |  |  | `0x140B54D20` | 0x10;0xe |
| `SpawnObjectiveBreakOut` | method |  |  | `0x140B546D0` |  |

### CAMERA_BEHAVIOR_ABC (0x1067, registrar `0x14096F470`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AttachModifier` | method |  |  | `0x140970450` | 0x106d |
| `DetachModifier` | method |  |  | `0x1409706A0` | 0x106d |
| `GetDepthOfFieldEnable` | method |  |  | `0x1409736E0` | 0xb |
| `GetDepthOfFieldFStop` | method |  |  | `0x140973E10` | 0xd |
| `GetDepthOfFieldFocusPlane` | method |  |  | `0x140973A70` | 0xd |
| `GetDepthOfFieldMacro` | method |  |  | `0x1409741E0` | 0xb |
| `GetFarClip` | method |  |  | `0x140973070` | 0xd |
| `GetNearClip` | method |  |  | `0x140972CC0` | 0xd |
| `GetPositionX` | method | 0 | 1 | `0x140971440` | 0xd |
| `GetPositionY` | method | 0 | 1 | `0x1409717F0` | 0xd |
| `GetPositionZ` | method | 0 | 1 | `0x140971BA0` | 0xd |
| `GetRotationX` | method |  |  | `0x140971D60` | 0xd |
| `GetRotationY` | method |  |  | `0x140972400` | 0xd |
| `GetRotationZ` | method |  |  | `0x140972860` | 0xd |
| `SetDepthOfFieldEnable` | method |  |  | `0x140973500` | 0xb |
| `SetDepthOfFieldFStop` | method |  |  | `0x140973C40` | 0xd |
| `SetDepthOfFieldFocusPlane` | method |  |  | `0x1409738A0` | 0xd |
| `SetDepthOfFieldMacro` | method |  |  | `0x140973FF0` | 0xb |
| `SetFarClip` | method |  |  | `0x140973250` | 0xd |
| `SetLookAtXYZ` | method |  |  | `0x140974630` | 0xd |
| `SetNearClip` | method |  |  | `0x140972EA0` | 0xd |
| `SetPositionX` | method |  |  | `0x140971250` | 0xd |
| `SetPositionY` | method |  |  | `0x140971600` | 0xd |
| `SetPositionZ` | method |  |  | `0x1409719B0` | 0xd |
| `SetRotXYZ` | method |  |  | `0x1409721C0` | 0xd |
| `SetRotationX` | method |  |  | `0x140971F50` | 0xd |
| `SetRotationY` | method |  |  | `0x1409725F0` | 0xd |
| `SetRotationZ` | method |  |  | `0x140972A50` | 0xd |
| `TeleportToAddress` | method |  |  | `0x1409743A0` | 0xfe8 |

### MATH (0x03EC, registrar `0x14069E320`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AbsFloat` | method |  |  | `0x14069FF50` |  |
| `AbsInt` | method |  |  | `0x14069FE50` |  |
| `AddFloat` | method |  |  | `0x1406A0AB0` |  |
| `AddInt` | method |  |  | `0x1406A0980` |  |
| `ArcCos` | method |  |  | `0x14069F480` |  |
| `ArcSin` | method |  |  | `0x14069F330` |  |
| `ArcTan` | method |  |  | `0x14069F5D0` |  |
| `Ceil` | method |  |  | `0x14069FC30` |  |
| `Cos` | method |  |  | `0x14069F0D0` |  |
| `DivideFloat` | method |  |  | `0x1406A11F0` |  |
| `DivideInt` | method |  |  | `0x1406A10C0` |  |
| `Floor` | method |  |  | `0x14069FB20` |  |
| `MaxFloat` | method |  |  | `0x1406A0590` |  |
| `MaxInt` | method |  |  | `0x1406A0330` |  |
| `MinFloat` | method |  |  | `0x1406A0460` |  |
| `MinInt` | method |  |  | `0x1406A0200` |  |
| `ModuloFloat` | method |  |  | `0x1406A0800` |  |
| `ModuloInt` | method |  |  | `0x1406A06C0` |  |
| `MultiplyFloat` | method |  |  | `0x1406A0F80` |  |
| `MultiplyInt` | method |  |  | `0x1406A0E50` |  |
| `Pi` | method |  |  | `0x14069F6E0` |  |
| `RandFloat` | method |  |  | `0x14069F950` |  |
| `RandInt` | method |  |  | `0x14069F7C0` |  |
| `Round` | method |  |  | `0x14069FD40` |  |
| `Sin` | method |  |  | `0x14069EFA0` | 0xd |
| `Sqrt` | method |  |  | `0x1406A0070` |  |
| `SubstractFloat` | method |  |  | `0x1406A0D20` |  |
| `SubstractInt` | method |  |  | `0x1406A0BF0` |  |
| `Tan` | method |  |  | `0x14069F200` |  |

### USER_ACTION_CONFIG_SERVICE (0x0FFD, registrar `0x1407B7B00`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x1407B85B0` |  |
| `SetMparGlobalActivationSetup` | method |  |  | `0x1407BA1A0` | 0x122b |
| `SetMparInputLock` | method |  |  | `0x1407B9E00` | 0xb;0xd |
| `SetMparUiDepthOverwriteFactor` | method |  |  | `0x1407B8FC0` | 0xd |
| `SetMparUiSnapLookAtY` | method |  |  | `0x1407B90C0` | 0xb |
| `SetMparUiSnapLookAtYBlend` | method |  |  | `0x1407B9260` | 0xd |
| `SetMparUiSnapLookAtYLocal` | method |  |  | `0x1407B9190` | 0xb |
| `SetParInputLock` | method |  |  | `0x1407B9FD0` | 0xb;0xd |
| `SetParUiDepthOverwriteFactor` | method |  |  | `0x1407B9A60` | 0xd |
| `SetParUiLookAtXDelta` | method |  |  | `0x1407B9560` | 0xd |
| `SetParUiLookAtYDelta` | method |  |  | `0x1407B9660` | 0xd |
| `SetParUiLookAtZDelta` | method |  |  | `0x1407B9760` | 0xd |
| `SetParUiQuadHeight` | method |  |  | `0x1407B9460` | 0xd |
| `SetParUiQuadWidth` | method |  |  | `0x1407B9360` | 0xd |
| `SetParUiScreenSizeMaxHeight` | method |  |  | `0x1407B9960` | 0xd |
| `SetParUiScreenSizeMinHeight` | method |  |  | `0x1407B9860` | 0xd |
| `SetParUiSnapLookAtY` | method |  |  | `0x1407B9B60` | 0xb |
| `SetParUiSnapLookAtYBlend` | method |  |  | `0x1407B9D00` | 0xd |
| `SetParUiSnapLookAtYLocal` | method |  |  | `0x1407B9C30` | 0xb |
| `SetUi3DMode` | method |  |  | `0x1407B87E0` | 0xb |
| `SetUiLookAtXDelta` | method |  |  | `0x1407B8AC0` | 0xd |
| `SetUiLookAtYDelta` | method |  |  | `0x1407B8BC0` | 0xd |
| `SetUiLookAtZDelta` | method |  |  | `0x1407B8CC0` | 0xd |
| `SetUiQuadHeight` | method |  |  | `0x1407B89C0` | 0xd |
| `SetUiQuadWidth` | method |  |  | `0x1407B88C0` | 0xd |
| `SetUiResource` | method |  |  | `0x1407B8680` | 0x4652 |
| `SetUiScreenSizeMaxHeight` | method |  |  | `0x1407B8EC0` | 0xd |
| `SetUiScreenSizeMinHeight` | method |  |  | `0x1407B8DC0` | 0xd |

### WINDOW_OPTIONS (0x086B, registrar `0x140158860`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetCameraDebugBehavior` | method |  |  | `0x14015B4F0` |  |
| `GetDebugLocatorsDynamic` | method |  |  | `0x1401596B0` |  |
| `GetDebugLocatorsStatic` | method |  |  | `0x140159A30` |  |
| `GetDisplaySkeletons` | method |  |  | `0x140159380` |  |
| `GetDisplayStreamingCamera` | method |  |  | `0x14015B850` |  |
| `GetEnableCameraWarnings` | method |  |  | `0x14015A5B0` |  |
| `GetEnableDebugLights` | method |  |  | `0x14015A990` |  |
| `GetEnableDefaultShading` | method |  |  | `0x14015C130` |  |
| `GetEnableDynParticle` | method |  |  | `0x14015A1D0` |  |
| `GetEnableEntityCatalogLocator` | method |  |  | `0x14015AD70` |  |
| `GetEnableMotionBlur` | method |  |  | `0x14015B130` |  |
| `GetEnableShadows` | method |  |  | `0x14015BE30` |  |
| `GetForceRefreshDisplay` | method |  |  | `0x140159DF0` |  |
| `GetTextureStreamingLowRes` | method |  |  | `0x14015BB30` |  |
| `SetCameraDebugBehavior` | method |  |  | `0x14015B310` |  |
| `SetDebugLocatorsDynamic` | method |  |  | `0x1401594F0` |  |
| `SetDebugLocatorsStatic` | method |  |  | `0x140159870` |  |
| `SetDisplaySkeletons` | method |  |  | `0x140159190` | 0xb |
| `SetDisplayStreamingCamera` | method |  |  | `0x14015B6D0` |  |
| `SetEnableCameraWarnings` | method |  |  | `0x14015A3B0` |  |
| `SetEnableDebugLights` | method |  |  | `0x14015A790` |  |
| `SetEnableDefaultShading` | method |  |  | `0x14015BFA0` |  |
| `SetEnableDynParticle` | method |  |  | `0x140159FD0` |  |
| `SetEnableEntityCatalogLocator` | method |  |  | `0x14015AB70` |  |
| `SetEnableMotionBlur` | method |  |  | `0x14015AF50` |  |
| `SetEnableShadows` | method |  |  | `0x14015BCA0` |  |
| `SetForceRefreshDisplay` | method |  |  | `0x140159BF0` |  |
| `SetTextureStreamingLowRes` | method |  |  | `0x14015B9B0` |  |

### COM_DATE_TIME (0x040C, registrar `0x1406A2240`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddDays` | method |  |  | `0x1406A5250` | 0xe |
| `AddHours` | method |  |  | `0x1406A53D0` | 0xe |
| `AddMinutes` | method |  |  | `0x1406A5550` | 0xe |
| `AddMonths` | method |  |  | `0x1406A50D0` | 0xe |
| `AddSeconds` | method |  |  | `0x1406A56D0` | 0xe |
| `AddYears` | method |  |  | `0x1406A4F40` | 0xe |
| `DayOfWeek` | method |  |  | `0x1406A3E90` |  |
| `ElapsedTimeInDays` | method |  |  | `0x1406A4330` | 0x40c;0xe |
| `ElapsedTimeInHours` | method |  |  | `0x1406A4540` | 0x40c;0xe |
| `GetDay` | method |  |  | `0x1406A3760` |  |
| `GetHour` | method |  |  | `0x1406A38D0` |  |
| `GetMillisecond` | method |  |  | `0x1406A3D20` |  |
| `GetMinute` | method |  |  | `0x1406A3A40` |  |
| `GetMonth` | method |  |  | `0x1406A35F0` |  |
| `GetSecond` | method |  |  | `0x1406A3BB0` |  |
| `GetYear` | method |  |  | `0x1406A3480` |  |
| `IsEarlierThan` | method |  |  | `0x1406A4950` | 0x40c;0xb |
| `IsLaterThan` | method |  |  | `0x1406A4B50` | 0x40c;0xb |
| `IsLaterTo` | method |  |  | `0x1406A4B50` | 0x40c;0xb |
| `IsSameAs` | method |  |  | `0x1406A4750` | 0x40c;0xb |
| `IsSameDayAs` | method |  |  | `0x1406A4D50` | 0x40c;0xb |
| `Now` | method |  |  | `0x1406A2CE0` |  |
| `SetDate` | method |  |  | `0x1406A3020` |  |
| `SetTime` | method |  |  | `0x1406A3230` |  |
| `ToLocalTime` | method |  |  | `0x1406A4050` |  |
| `ToUTC` | method |  |  | `0x1406A41C0` |  |
| `Today` | method |  |  | `0x1406A2E80` |  |

### ADDRESS (0x0FE8, registrar `0x140A26720`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetEnableDisplayDebug` | method |  |  | `0x140A2A8D0` | 0xb |
| `GetEnableTextDebug` | method |  |  | `0x140A2A9B0` | 0xb |
| `GetHead` | method | 0 | 1 | `0x140A298B0` |  |
| `GetOrientation` | method |  |  | `0x140A29130` |  |
| `GetPitch` | method |  |  | `0x140A29C70` |  |
| `GetPosition` | method |  |  | `0x140A281E0` |  |
| `GetPositionX` | method | 0 | 1 | `0x140A285F0` |  |
| `GetPositionY` | method | 0 | 1 | `0x140A289B0` |  |
| `GetPositionZ` | method | 0 | 1 | `0x140A28D70` |  |
| `GetRoll` | method |  |  | `0x140A294F0` |  |
| `Move` | method | 4 | 3 | `0x140A2AB70` | 0xd;0xb |
| `MoveX` | method |  |  | `0x140A2ADF0` | 0xd;0xb |
| `MoveY` | method | 2 | 1 | `0x140A2B000` | 0xd;0xb |
| `MoveZ` | method | 2 | 1 | `0x140A2B210` | 0xd;0xb |
| `Set` | method | 7 | 9 | `0x140A278B0` | 0xd |
| `SetFromAddress` | method |  |  | `0x140A27C50` | 0xfe8 |
| `SetFromAddressWithOffset` | method | 7 | 36 | `0x140A2A310` | 0xfe8;0xd |
| `SetFromOffsetFromAddress` | method | 7 | 2 | `0x140A29F80` | 0xfe8;0xd |
| `SetHead` | method | 1 | 2 | `0x140A296C0` |  |
| `SetOrientation` | method | 3 | 2 | `0x140A28F40` |  |
| `SetPitch` | method |  |  | `0x140A29A80` |  |
| `SetPosition` | method | 3 | 3 | `0x140A27FE0` |  |
| `SetPositionX` | method |  |  | `0x140A28400` |  |
| `SetPositionY` | method |  |  | `0x140A287C0` |  |
| `SetPositionZ` | method |  |  | `0x140A28B80` |  |
| `SetRoll` | method |  |  | `0x140A29300` |  |
| `SetEnableDisplayDebug` | property |  |  |  | 0xb |
| `SetEnableTextDebug` | property |  |  |  | 0xb |

### COMMUNICATOR (0x0001, registrar `0x14057E1E0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddLocalVariableBool` | method | 2 | 103 | `0x140584D20` | 0x10;0xb |
| `AddLocalVariableFloat` | method | 2 | 47 | `0x1405851C0` | 0x10;0xd |
| `AddLocalVariableInt` | method | 2 | 16 | `0x140584F80` | 0x10;0xe |
| `AddLocalVariableString` | method | 2 | 6 | `0x140585420` | 0x10 |
| `DisableGameSave` | method |  |  | `0x140586250` |  |
| `DumpVariables` | method |  |  | `0x140584B70` |  |
| `FullDump` | method |  |  | `0x140586040` | 0x10 |
| `GetID` | method |  |  | `0x140582EE0` | 0xe |
| `GetName` | method | 0 | 356 | `0x140583050` | 0x10 |
| `GetType` | method |  |  | `0x140582D70` | 0xe |
| `GetVariableBool` | method | 1 | 81 | `0x140583870` | 0x10;0xb |
| `GetVariableCRC32` | method |  |  | `0x140583F60` | 0x10;0xe |
| `GetVariableFloat` | method | 1 | 15 | `0x140583CF0` | 0x10;0xd |
| `GetVariableInt` | method | 1 | 21 | `0x140583AB0` | 0x10;0xe |
| `GetVariableString` | method | 1 | 1 | `0x140585960` | 0x10 |
| `HasVariable` | method | 1 | 1 | `0x140583630` | 0x10;0xe |
| `IsLoaded` | method |  |  | `0x14057E060` | 0xb |
| `Load` | method |  |  | `0x14057DED0` |  |
| `RemoveLocalVariable` | method | 1 | 24 | `0x140585BF0` | 0x10 |
| `RemoveLocalVariables` | method |  |  | `0x140585E40` |  |
| `SetVariableBool` | method | 2 | 204 | `0x1405841A0` | 0x10;0xb |
| `SetVariableCRC32` | method |  |  | `0x140584890` | 0x10 |
| `SetVariableFloat` | method | 2 | 90 | `0x140584640` | 0x10;0xd |
| `SetVariableInt` | method | 2 | 19 | `0x140584400` | 0x10;0xe |
| `SetVariableString` | method |  |  | `0x1405856C0` | 0x10 |
| `TestExport` | method |  |  | `0x140582B70` | 0x1 |

### DISPLAY_MANAGER (0x0803, registrar `0x140152BC0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `DisableLOD` | method |  |  | `0x140154210` | 0xb |
| `DisableRendererHUD` | method |  |  | `0x140155670` |  |
| `DisableTextureStreaming` | method |  |  | `0x140154420` | 0xb |
| `EnableCloseUpShadows` | method |  |  | `0x1401547F0` | 0xb |
| `EnableRendererHUD` | method |  |  | `0x140155620` |  |
| `EnableShadows` | method |  |  | `0x1401546F0` | 0xb |
| `GetCurrentCamera` | method |  |  | `0x140155B70` | 0x7d7 |
| `GetDebugFont` | method |  |  | `0x140153FC0` | 0x82e |
| `GetDisplayLoadingZones` | method |  |  | `0x140153C50` | 0xb |
| `GetDisplayPhysics` | method |  |  | `0x140153830` | 0xb |
| `GetDisplayPrimitives` | method |  |  | `0x140153A40` | 0xb |
| `GetFrameDeltaTime` | method |  |  | `0x140155A50` | 0xd |
| `GetFrameTime` | method |  |  | `0x140155950` | 0xd |
| `IsLODDisabled` | method |  |  | `0x140154310` | 0xb |
| `IsRecordingScreenShots` | method |  |  | `0x140155530` | 0xb |
| `IsTextureStreamingDisabled` | method |  |  | `0x1401544F0` | 0xb |
| `RendererHUDExtra` | method |  |  | `0x1401557C0` | 0x10;0xd |
| `RendererHUDInits` | method |  |  | `0x1401556C0` | 0xe |
| `SetDisplayLoadingZones` | method |  |  | `0x140153D60` | 0xb |
| `SetDisplayPhysics` | method |  |  | `0x140153940` | 0xb |
| `SetDisplayPrimitives` | method |  |  | `0x140153B50` | 0xb |
| `SetParticleTimeScale` | method |  |  | `0x1401545E0` | 0xd |
| `SetViewportList` | method |  |  | `0x1401540A0` | 0x81d |
| `StartScreenShotsRecording` | method |  |  | `0x1401551D0` | 0x10;0xe |
| `TakeCapturePng` | method |  |  | `0x140155DA0` |  |
| `TakeScreenShot` | method |  |  | `0x140153E60` | 0x10 |
| `GetGamma` | property |  |  |  | 0xd |
| `GetUpdateFlows` | property |  |  |  | 0xb |
| `SetGamma` | property |  |  |  | 0xd |
| `SetUpdateFlows` | property |  |  |  | 0xb |

### ENTITY_ABC (0x07D6, registrar `0x1401EBC60`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AttachChild` | method |  |  | `0x1401EE410` | 0x7d6 |
| `BroadcastFXEvent` | method |  |  | `0x1401F1E70` | 0x10 |
| `Detach` | method |  |  | `0x1401EE250` |  |
| `GetAreaFXRoot` | method |  |  | `0x1401F26D0` | 0x87e |
| `GetBoneId` | method |  |  | `0x1401F2900` | 0x10;0xe |
| `GetBonePosition` | method |  |  | `0x1401F2BC0` | 0xe;0x19 |
| `GetBoneRotation` | method |  |  | `0x1401F2EC0` | 0xe;0x19 |
| `GetFxTag` | method |  |  | `0x1401F2090` | 0x10 |
| `GetGlobalPosition` | method | 0 | 2 | `0x1401F0920` | 0x19 |
| `GetGlobalRotation` | method |  |  | `0x1401F0B30` | 0x19 |
| `GetLocalPosition` | method |  |  | `0x1401EFF10` | 0x19 |
| `GetLocalRotation` | method |  |  | `0x1401F0110` | 0x19 |
| `GetSceneZone` | method |  |  | `0x1401F2450` | 0x87e |
| `InvokeFXEvent` | method |  |  | `0x1401F1470` | 0x10;0xd |
| `InvokeFXEventAt` | method |  |  | `0x1401F1750` | 0x10;0xd;0x19 |
| `InvokeFXEventInterpolate` | method |  |  | `0x1401F1AA0` | 0x10;0xd;0x19 |
| `InvokeFXEventNow` | method | 1 | 1666 | `0x1401F11C0` | 0x10 |
| `SetActiveRecursive` | method |  |  | `0x1401F3690` | 0xb |
| `SetGlobalPosition` | method |  |  | `0x1401F0420` | 0x19 |
| `SetGlobalRotation` | method |  |  | `0x1401F0660` | 0x19 |
| `SetLocalMatrix` | method |  |  | `0x1401EF8A0` | 0x19 |
| `SetLocalPosition` | method |  |  | `0x1401EF610` | 0x19 |
| `SetLocalRotation` | method |  |  | `0x1401EFC50` | 0x19 |
| `SetNode` | method |  |  | `0x1401EE650` |  |
| `SetVisibilityRecursive` | method |  |  | `0x1401F31F0` | 0xb |

### GS_GLOBAL_VARIABLES (no class id, registrar `0x14050E8E0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddVariableBool` | method |  |  | `0x1404F61C0` |  |
| `AddVariableComInstance` | method |  |  | `0x1404F6320` |  |
| `AddVariableFloat` | method |  |  | `0x1404F62A0` |  |
| `AddVariableGameObject` | method |  |  | `0x1404F6330` |  |
| `AddVariableInt` | method |  |  | `0x1404F6230` |  |
| `AddVariableString` | method |  |  | `0x1404F6310` |  |
| `AddVariableVector4` | method |  |  | `0x1404F6340` |  |
| `GetVariableBool` | method | 1 | 81 | `0x1404F6450` |  |
| `GetVariableComInstance` | method |  |  | `0x1404F6590` |  |
| `GetVariableFloat` | method | 1 | 15 | `0x1404F6520` |  |
| `GetVariableGameObject` | method |  |  | `0x1404F65A0` |  |
| `GetVariableInt` | method | 1 | 21 | `0x1404F64B0` |  |
| `GetVariableString` | method | 1 | 1 | `0x1404F6580` |  |
| `GetVariableVector4` | method |  |  | `0x1404F65B0` |  |
| `HasVariable` | method | 1 | 1 | `0x1404F6400` |  |
| `OutputVariables` | method |  |  | `0x140139FF0` |  |
| `RemoveVariable` | method |  |  | `0x1404F63B0` |  |
| `SetVariableBool` | method | 2 | 204 | `0x1404F6620` |  |
| `SetVariableComInstance` | method |  |  | `0x1404F6760` |  |
| `SetVariableFloat` | method | 2 | 90 | `0x1404F66C0` |  |
| `SetVariableGameObject` | method |  |  | `0x1404F6770` |  |
| `SetVariableInt` | method | 2 | 19 | `0x1404F6670` |  |
| `SetVariableString` | method |  |  | `0x1404F6710` |  |
| `SetVariableVector4` | method |  |  | `0x1404F6780` |  |

### SEQUENCE_CONTROLLER_PLAY (0x10C2, registrar `0x140710C10`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `HideAndStop` | method |  |  | `0x140711F10` |  |
| `MuteDialogs` | method |  |  | `0x140712AF0` |  |
| `OnCamsys` | method |  |  | `0x140131250` | 0x10 |
| `OnChoiceEvent` | method |  |  | `0x140131250` | 0x10;0x1197 |
| `OnDeferredStart` | method |  |  | `0x140712CC0` |  |
| `OnEndOfMovieReached` | method |  |  | `0x140131250` | 0xe |
| `OnEndOfMovieReachedEx` | method |  |  | `0x140131250` | 0xe;0x10 |
| `OnFinish` | method |  |  | `0x140131250` | 0x1197 |
| `OnInstanceReleased` | method |  |  | `0x140131250` | 0x1197 |
| `OnInstanciated` | method |  |  | `0x140131250` | 0x1197 |
| `OnInterrupted` | method |  |  | `0x140131250` | 0x1197 |
| `OnMparEvent` | method |  |  | `0x140131250` | 0x10;0xe;0x1197 |
| `OnParEvent` | method |  |  | `0x140131250` | 0x10;0xe;0x1197 |
| `OnPause` | method |  |  | `0x140131250` | 0x1197 |
| `OnResume` | method |  |  | `0x140131250` | 0x1197 |
| `OnScriptTop` | method |  |  | `0x140131250` | 0x10;0xb;0x1197 |
| `OnStart` | method |  |  | `0x140131250` | 0x1197 |
| `OnStartMovie` | method |  |  | `0x1407120D0` | 0xe;0x1197 |
| `OnStopMovie` | method |  |  | `0x1407122C0` | 0xe;0x1197 |
| `Pause` | method | 0 | 233 | `0x140712770` |  |
| `Play` | method |  |  | `0x140711A70` |  |
| `Resume` | method | 0 | 242 | `0x140712930` |  |
| `SoftInterrupt` | method |  |  | `0x1407124B0` |  |
| `UnMuteDialogs` | method |  |  | `0x140712AF0` |  |

### PHYSICS_CLOTH (0x0829, registrar `0x1401C73A0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ActivateColliders` | method |  |  | `0x1401CBB60` | 0x1;0xb;0x10 |
| `BlendState` | method |  |  | `0x1401CA0F0` | 0x1;0x10;0xd |
| `Enable` | method |  |  | `0x1401C8720` | 0x1;0xb |
| `EnableTransitions` | method |  |  | `0x1401C8B70` | 0x1 |
| `Exist` | method |  |  | `0x1401C8940` | 0x1;0xb |
| `FreezeUpdate` | method |  |  | `0x1401CB600` | 0x1;0xb;0x10 |
| `GetClothState` | method |  |  | `0x1401C92E0` | 0x1;0x10 |
| `GetState` | method |  |  | `0x1401C9DE0` | 0x1;0x10 |
| `PreSimulate` | method |  |  | `0x1401CB8C0` | 0x1;0xd;0x10 |
| `ResetClothState` | method |  |  | `0x1401C8DB0` | 0x1;0x10 |
| `ResetState` | method |  |  | `0x1401C98B0` | 0x1;0x10 |
| `SetClothState` | method |  |  | `0x1401C9020` | 0x1;0x10 |
| `SetHighFramerateFactor` | method |  |  | `0x1401CA690` | 0x1;0xd;0x10 |
| `SetLODDistance` | method |  |  | `0x1401CB090` | 0x1;0xd;0x10 |
| `SetLocalToEntity` | method |  |  | `0x1401CB320` | 0x1;0x10;0xd |
| `SetNextClothState` | method |  |  | `0x1401C95F0` | 0x1;0x10 |
| `SetState` | method |  |  | `0x1401C9B20` | 0x1;0x10 |
| `SetTransitionDistance` | method |  |  | `0x1401CAE00` | 0x1;0xd;0x10 |
| `SetTransitionDuration` | method |  |  | `0x1401CAB60` | 0x1;0xd;0x10 |
| `SetVelocityLimit` | method |  |  | `0x1401CA940` | 0x1;0xd |
| `SetWindGlobalScale` | method |  |  | `0x1401C8470` | 0x1;0xd;0x10 |
| `SetWindLocalDeadZone` | method |  |  | `0x1401CA3F0` | 0x1;0xd;0x10 |
| `SetWindLocalScale` | method |  |  | `0x1401C81C0` | 0x1;0xd;0x10 |

### DIALOG_CONFIG_SERVICE (0x0FF3, registrar `0x1407AF450`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x1407AFD40` |  |
| `ClearPlayerUILocation` | method |  |  | `0x1407B0FA0` | 0xe |
| `ClearUILocation` | method |  |  | `0x1407B0B40` |  |
| `EnableGridGUI` | method |  |  | `0x1407B1390` | 0xb |
| `ForcePlayerUILocation` | method |  |  | `0x1407B0E00` | 0xe;0xd |
| `ForcePlayerUILocationFromEntity` | method |  |  | `0x1407B0C80` | 0xe;0xfda |
| `ForceUILocation` | method |  |  | `0x1407B09D0` | 0xd |
| `ForceUILocationFromEntity` | method |  |  | `0x1407B0880` | 0xfda |
| `GetConfig` | method |  |  | `0x1407B1AE0` | 0xfb6 |
| `NotifyChange` | method |  |  | `0x1407B1C80` |  |
| `SetDebugDisplay` | method |  |  | `0x1407B0220` | 0xb |
| `SetDefaultConfig` | method |  |  | `0x1407B1750` | 0xfb6 |
| `SetDefaultThoughtConfig` | method |  |  | `0x1407B15F0` | 0xfeb |
| `SetDialogSingleChoiceBehavior` | method |  |  | `0x1407B0780` | 0xe |
| `SetInputLayoutStyle` | method |  |  | `0x1407B0670` | 0xe |
| `SetInputStyle` | method |  |  | `0x1407B0370` | 0xe |
| `SetInputThreshold` | method |  |  | `0x1407B0470` | 0xe;0xd |
| `SetInputValidationStyle` | method |  |  | `0x1407B0570` | 0xe |
| `SetThoughtListConfig` | method |  |  | `0x1407B1490` | 0xfec |
| `SetUiResource` | method |  |  | `0x1407AFE90` | 0x4652 |
| `SetUiSubtitleResource` | method |  |  | `0x1407B0030` | 0x4652 |

### PARTICLE_EMITTER (0x07E3, registrar `0x14029F360`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x1402A4060` |  |
| `GetNumParticles` | method |  |  | `0x1402AA590` | 0xe |
| `SetActive` | method | 1 | 5862 | `0x1402AA380` | 0xb |
| `SetNumParticles` | method |  |  | `0x1402AA180` | 0xe |
| `SetParticleShape` | method |  |  | `0x1402A39C0` | 0x7e4 |
| `SetParticleShapeNull` | method |  |  | `0x1402A3C00` |  |
| `SetSeed` | method |  |  | `0x1402A37E0` | 0xe |
| `SetShaderController` | method |  |  | `0x1402A9F50` | 0x10;0xd |
| `SetSize` | method |  |  | `0x1402A3E00` | 0xd |
| `Spawn` | method |  |  | `0x1402A8150` | 0xe |
| `SpawnAt` | method |  |  | `0x1402A8590` | 0xe;0x19 |
| `SpawnAtDir` | method |  |  | `0x1402A8A10` | 0xe;0x19 |
| `SpawnAtDirLOD` | method |  |  | `0x1402A8CA0` | 0xe;0x19 |
| `SpawnAtLOD` | method |  |  | `0x1402A87D0` | 0xe;0x19 |
| `SpawnAtTransform` | method |  |  | `0x1402A94B0` | 0xe;0x19 |
| `SpawnAtTransformLOD` | method |  |  | `0x1402A9740` | 0xe;0x19 |
| `SpawnAtTransformScaled` | method |  |  | `0x1402A99D0` | 0xe;0x19;0xd |
| `SpawnAtTransformScaledLOD` | method |  |  | `0x1402A9C90` | 0xe;0x19;0xd |
| `SpawnBlast` | method |  |  | `0x1402A8F30` | 0xe;0x19;0xd |
| `SpawnBlastLOD` | method |  |  | `0x1402A91F0` | 0xe;0x19;0xd |
| `SpawnLOD` | method |  |  | `0x1402A8370` | 0xe |

### STORYBOARD (0x107E, registrar `0x140A0B080`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `BlockCurrentInitScene` | method |  |  | `0x140A0D6E0` | 0xb |
| `BlockCurrentLoadingScene` | method |  |  | `0x140A0D4D0` | 0xb |
| `CopyLabelsToVector` | method |  |  | `0x140A0DA90` | 0x27 |
| `GetCurrentLabel` | method |  |  | `0x140A0E3F0` | 0x10 |
| `JumpFromLastSave` | method |  |  | `0x140A0E600` |  |
| `Next` | method |  |  | `0x140A0C940` |  |
| `NextExplicit` | method |  |  | `0x140A0DE50` | 0x10 |
| `NextExplicitByID` | method |  |  | `0x140A0E7B0` | 0xe;0xb |
| `NextInternal` | method |  |  | `0x140A0CC90` |  |
| `Pause` | method | 0 | 233 | `0x140A0C5A0` |  |
| `PreloadNextElement` | method |  |  | `0x140A0D8F0` |  |
| `ProcessMessage` | method |  |  | `0x140A0CE30` | 0x10 |
| `RegisterElement` | method |  |  | `0x140A0D070` | 0x107f |
| `RegisterScene` | method |  |  | `0x140A0D2A0` | 0x1135 |
| `Resume` | method | 0 | 242 | `0x140A0C770` |  |
| `Run` | method |  |  | `0x140A0BD30` | 0x1078 |
| `RunElement` | method |  |  | `0x140A0C190` | 0x1078;0x107f |
| `RunNoSave` | method |  |  | `0x140A0BF60` | 0x1078 |
| `SetAutoNextMode` | method |  |  | `0x140A0E230` | 0xe |
| `StartAutoNext` | method |  |  | `0x140A0E060` | 0xd |
| `Stop` | method | 0 | 242 | `0x140A0C400` |  |
| `PrefetchElement` | property |  |  |  | 0x10 |
| `RunSelectionMenu` | property |  |  |  | 0x1078 |

### PEDESTRIAN_MANAGER (0x121E, registrar `0x140CDC8B0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddEntityOfInterest` | method |  |  | `0x140CFAE40` | 0xfda |
| `AddEntityOfInterestConfiguration` | method |  |  | `0x140CFB3B0` | 0xfda;0x36b7 |
| `AddPointOfInterest` | method |  |  | `0x140CFA580` | 0xfe8 |
| `AddPointOfInterestConfiguration` | method |  |  | `0x140CFAAF0` | 0xfe8;0x36b7 |
| `AddTags` | method | 2 | 20 | `0x140CDE5B0` | 0xfa6;0x10 |
| `AttachGroupToSystem` | method |  |  | `0x140CDDC40` | 0x23;0x10ee |
| `AttachProp` | method |  |  | `0x140CDEE80` | 0xfa6;0x10ef |
| `BreakGroup` | method |  |  | `0x140CDE060` | 0x23 |
| `DetachProp` | method |  |  | `0x140CDF1E0` | 0xfa6;0x10ef |
| `HasTag` | method | 2 | 112 | `0x140CDEB60` | 0xfa6;0x10;0xb |
| `HidePedestrians` | method | 0 | 2 | `0x140CDF540` |  |
| `ImportGraphFromXml` | method |  |  | `0x1401311A0` | 0x10 |
| `RemoveAllPedestrians` | method |  |  | `0x140CDE3A0` |  |
| `RemoveEntityOfInterest` | method |  |  | `0x140CFB0F0` | 0xfda |
| `RemovePointOfInterest` | method |  |  | `0x140CFA830` | 0xfe8 |
| `RemoveTag` | method |  |  | `0x140CDE880` | 0xfa6;0x10 |
| `SetMotionGraphFromArchetype` | method |  |  | `0x140CDF6F0` | 0xfa6;0x1220 |
| `SetNextSmartObjectFilter` | method | 2 | 23 | `0x140CDD950` | 0xfa6;0x10 |
| `ShowPedestrians` | method |  |  | `0x140CDF540` |  |
| `SpawnPedestrian` | method |  |  | `0x140CDD440` | 0xd;0x1220 |

### SCRIPT_ZONE (0x0FC5, registrar `0x1408C8010`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddShape` | method |  |  | `0x1408C9A70` | 0x108c |
| `GetActive` | method |  |  | `0x1408C9540` |  |
| `GetFilteringEntity` | method |  |  | `0x1408CD570` | 0xfa6 |
| `GetShapeAperture` | method |  |  | `0x1408CE3A0` | 0xe;0xd |
| `GetShapeDirection` | method | 2 | 1 | `0x1408CE640` | 0xe;0xb;0xd |
| `GetShapeHead` | method |  |  | `0x1408CF130` | 0xe;0xb;0xd |
| `GetShapePitch` | method |  |  | `0x1408CEEA0` | 0xe;0xb;0xd |
| `GetShapePosition` | method |  |  | `0x1408CEAE0` | 0xe;0xb;0x19 |
| `GetShapeRoll` | method |  |  | `0x1408CF3C0` | 0xe;0xb;0xd |
| `GetShow` | method |  |  | `0x1408CD1D0` | 0xb |
| `GetZoneType` | method |  |  | `0x1408CD9E0` | 0xe |
| `Hide` | method | 0 | 3220 | `0x1408CC810` |  |
| `RebuildShapes` | method |  |  | `0x1408C9ED0` |  |
| `RemoveShape` | method |  |  | `0x1408C9CA0` | 0x108c |
| `SetActive` | method | 1 | 5862 | `0x1408C93B0` | 0xb |
| `SetFilteringEntity` | method |  |  | `0x1408CD380` | 0xfa6 |
| `SetShow` | method |  |  | `0x1408CD030` | 0xb |
| `SetZoneType` | method | 1 | 1 | `0x1408CD7E0` | 0xe |
| `Show` | method | 0 | 3556 | `0x1408CC660` |  |
| `StopScript` | method | 0 | 102 | `0x1408CDBA0` |  |
| `OnCamEntry` | property |  |  |  | 0xe |
| `OnCamExit` | property |  |  |  | 0xe |
| `OnCamInner` | property |  |  |  | 0xe |
| `OnCamOutter` | property |  |  |  | 0xe |
| `OnEntry` | property |  |  |  | 0xfda;0x10 |
| `OnExit` | property |  |  |  | 0xfda;0x10 |
| `OnInner` | property |  |  |  | 0xfda;0x10 |
| `OnOutter` | property |  |  |  | 0xfda;0x10 |

### WALLCLIMB_GP_CONTROLLER (0x1003, registrar `0x1409241B0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `FastMotorDownStart` | method |  |  | `0x140131250` |  |
| `FastMotorDownStop` | method |  |  | `0x140131250` |  |
| `FastMotorUpStart` | method |  |  | `0x140131250` |  |
| `FastMotorUpStop` | method |  |  | `0x140131250` |  |
| `JumpStartMotorDown` | method |  |  | `0x140131250` |  |
| `JumpStartMotorUp` | method |  |  | `0x140131250` |  |
| `JumpStartNoMotor` | method |  |  | `0x140131250` |  |
| `JumpStopMotorDown` | method |  |  | `0x140131250` |  |
| `JumpStopMotorUp` | method |  |  | `0x140131250` |  |
| `JumpStopNoMotor` | method |  |  | `0x140131250` |  |
| `OnInstanciated` | method |  |  | `0x140131250` |  |
| `OnPostInstanciated` | method |  |  | `0x140924D80` |  |
| `RopeAngleThreshold` | method |  |  | `0x140131250` |  |
| `RopeHasCollided` | method |  |  | `0x140131250` |  |
| `SlowMotorDownStart` | method |  |  | `0x140131250` |  |
| `SlowMotorDownStop` | method |  |  | `0x140131250` |  |
| `SlowMotorUpStart` | method |  |  | `0x140131250` |  |
| `SlowMotorUpStop` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140924A30` |  |
| `Stop` | method | 0 | 242 | `0x140924BE0` |  |

### CAMERA_DIRECTOR (0x106C, registrar `0x1409CCFA0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Attach` | method | 3 | 827 | `0x1409CE930` | 0xfda;0xd |
| `ColliderDefault` | method |  |  | `0x1409D0220` |  |
| `ColliderExcludePlayer` | method |  |  | `0x1409D04E0` | 0xb |
| `ColliderForceDisable` | method |  |  | `0x1409D00E0` |  |
| `ColliderForceEnable` | method |  |  | `0x1409CFFA0` |  |
| `ColliderSetRadius` | method |  |  | `0x1409D0360` | 0xd |
| `CreateContext` | method |  |  | `0x1409CF010` | 0x10;0xe |
| `CreateDriver` | method |  |  | `0x1409CEDE0` | 0x10;0xd;0xb |
| `DestroyContext` | method |  |  | `0x1409CF250` | 0x10 |
| `Detach` | method |  |  | `0x1409CEBC0` | 0xfda |
| `EnableInputsCamSysOrient` | method |  |  | `0x1409D0660` | 0xb |
| `EnableInputsCinematicOrient` | method |  |  | `0x1409D07E0` | 0xb |
| `ResetContext` | method |  |  | `0x1409CF5E0` | 0x10 |
| `SetContextPriority` | method |  |  | `0x1409CF400` | 0x10;0xe |
| `SetTriggerEvents` | method |  |  | `0x1409CE7A0` | 0xb |
| `SwitchBehaviorGetIndex` | method |  |  | `0x1409CFCC0` | 0xe |
| `SwitchBehaviorSetIndex` | method |  |  | `0x1409CFE20` | 0xe |
| `SwitchNextBehavior` | method |  |  | `0x1409CF790` |  |
| `SwitchPrevBehavior` | method |  |  | `0x1409CFA30` |  |

### GAMEPLAY_GRID (0x0FB4, registrar `0x140A8CB40`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ApplyShaderControllerGrid` | method |  |  | `0x140A8EBB0` | 0x10;0xd |
| `ComputeBestInitialYawCameraAngle` | method |  |  | `0x140A8E3F0` | 0xd |
| `ComputeBestInitialYawCameraAngle2` | method |  |  | `0x140A8E510` | 0xd |
| `InvokeFxEventGrid` | method |  |  | `0x140A8EA10` | 0x10 |
| `IsEnable` | method |  |  | `0x140A8D800` | 0xb |
| `RegisterActionContext` | method |  |  | `0x140A8E6B0` | 0x1228;0xb |
| `RegisterItem` | method |  |  | `0x140A8D900` | 0xfda;0xd |
| `RegisterPath` | method |  |  | `0x140A8DEF0` | 0x123e |
| `Reset` | method |  |  | `0x140A8D3E0` |  |
| `SetCharacter` | method |  |  | `0x140A8D440` | 0xfa6 |
| `SetDebugDisplay` | method |  |  | `0x140A8E2F0` | 0xb |
| `SetEnable` | method |  |  | `0x140A8D6F0` | 0xb |
| `SetPlayerIndex` | method |  |  | `0x140A8D5F0` | 0xe |
| `ShowItems` | method |  |  | `0x140A8DC00` | 0xb |
| `ShowPaths` | method |  |  | `0x140A8E1E0` | 0xb |
| `UnregisterActionContext` | method |  |  | `0x140A8E860` | 0x1228;0xb |
| `UnregisterItem` | method |  |  | `0x140A8DAA0` | 0xfda |
| `UnregisterPath` | method |  |  | `0x140A8E050` | 0x123e |
| `UpdateSettings` | method |  |  | `0x140A8DD20` | 0xfb5 |

### MESH (0x07D9, registrar `0x14028CEE0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetCastShadows` | method |  |  | `0x14028FA70` | 0xb |
| `GetDiversityOffset` | method |  |  | `0x140291060` |  |
| `HideMaterial` | method |  |  | `0x140292350` | 0x855 |
| `HideMaterialShadow` | method |  |  | `0x1402927F0` | 0x855 |
| `SetCastShadows` | method |  |  | `0x14028FC60` |  |
| `SetCastStaticShadow` | method |  |  | `0x140290B90` | 0xb |
| `SetDisplayFlag` | method |  |  | `0x140291240` |  |
| `SetDiversityOffset` | method |  |  | `0x140290E90` |  |
| `SetExcludeFromGI` | method |  |  | `0x1402902D0` | 0xb |
| `SetExcludeFromIBL` | method |  |  | `0x140290500` | 0xb |
| `SetForceGI` | method |  |  | `0x140290730` | 0xb |
| `SetForceIBL` | method |  |  | `0x140290960` | 0xb |
| `SetGlobalVisibility` | method |  |  | `0x14028FE90` |  |
| `SetShaderController` | method |  |  | `0x1402914F0` |  |
| `SetUseSceneZone` | method |  |  | `0x140292A40` | 0xb |
| `SetVisible` | method |  |  | `0x1402900A0` |  |
| `ShowMaterial` | method |  |  | `0x140292100` | 0x855 |
| `ShowMaterialShadow` | method |  |  | `0x1402925A0` | 0x855 |

### WORLD (0x0FB1, registrar `0x1409648F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddContainer` | method |  |  | `0x1409650B0` | 0xff9 |
| `BroadcastFXEventAt` | method |  |  | `0x140968C70` | 0x10;0xd;0x19 |
| `BroadcastFXEventInterpolate` | method |  |  | `0x140968FC0` | 0x10;0xd;0x19 |
| `BroadcastFXEventNow` | method |  |  | `0x140968730` | 0x10 |
| `BroadcastFxEvent` | method |  |  | `0x140968990` | 0x10;0xd |
| `BroadcastShaderControllerOnCharacters` | method |  |  | `0x140969380` | 0x10;0xd |
| `Clean` | method |  |  | `0x140965FD0` |  |
| `DisplayGrid` | method |  |  | `0x140965C70` |  |
| `DumpPhysicToFile` | method |  |  | `0x140966180` | 0xe;0x10 |
| `GetSceneGraph` | method |  |  | `0x140968390` | 0x7d5 |
| `GetSphericalHarmonicMultiplier` | method |  |  | `0x140968010` |  |
| `HideGrid` | method |  |  | `0x140965E20` |  |
| `RemoveContainer` | method |  |  | `0x1409652F0` | 0xff9 |
| `SetGridColor` | method |  |  | `0x140965AA0` | 0x13 |
| `SetGridOffsetY` | method |  |  | `0x140965700` | 0xd |
| `SetGridSize` | method |  |  | `0x140965530` | 0xd |
| `SetGridSubdivision` | method |  |  | `0x1409658D0` | 0xe |
| `SetSphericalHarmonicMultiplier` | method |  |  | `0x1409681D0` | 0xd |

### ACTION3D_CONTEXT (0x1228, registrar `0x140878D00`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ActivateSingleVisibilityTag` | method |  |  | `0x14087A9B0` | 0x10 |
| `CallActionDisplayFunction` | method |  |  | `0x14087B640` | 0x11da;0x10 |
| `CallActionDisplayFunctionAdvanced` | method |  |  | `0x14087B910` | 0x11da;0x10;0x405 |
| `ClearActions` | method |  |  | `0x14087A170` |  |
| `DeactivateSingleVisibilityTag` | method |  |  | `0x14087ABD0` | 0x10 |
| `GetActionVisibilityTag` | method |  |  | `0x14087A530` | 0x11da;0x10 |
| `HideSingleAction` | method |  |  | `0x14087B040` | 0x11da;0xb |
| `RegisterAction` | method |  |  | `0x140879790` | 0x11da;0x122a |
| `RegisterActionsFrom` | method |  |  | `0x140879CD0` | 0x1228 |
| `RegisterActionsWithConfigFrom` | method |  |  | `0x140879F00` | 0x1228;0x122a |
| `SetActionsActivationFrozen` | method |  |  | `0x14087A320` | 0xb |
| `SetActive` | method | 1 | 5862 | `0x140879580` | 0xb |
| `SetCountScreenActions` | method |  |  | `0x14087BCC0` | 0xb |
| `SetInteractive` | method |  |  | `0x14087A7A0` | 0xb |
| `SetVisibilityTag` | method |  |  | `0x14087AE10` | 0x10 |
| `UnregisterAction` | method |  |  | `0x140879AA0` | 0x11da |
| `UpdateActionConfig` | method |  |  | `0x14087B2F0` | 0x11da;0x122a |

### COM_SOUND_ACOUSTICS_MGR (0x1263, registrar `0x1409F9AC0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ForceApplySettingsNow` | method |  |  | `0x1409FDA40` |  |
| `OCCLUSION_OVERRIDE_SetOcclusion_Address` | method |  |  | `0x1409FCA00` | 0xfc5;0xfe8;0xd |
| `OCCLUSION_OVERRIDE_SetOcclusion_Address_AnyZone` | method |  |  | `0x1409FCE10` | 0xfc5;0xfe8;0xd |
| `OCCLUSION_OVERRIDE_SetOcclusion_GameObject` | method |  |  | `0x1409FD160` | 0xfc5;0x3b;0xd |
| `OCCLUSION_OVERRIDE_SetOcclusion_GameObject_AnyZone` | method |  |  | `0x1409FD650` | 0xfc5;0x3b;0xd |
| `OCCLUSION_OVERRIDE_SetOcclusion_ScriptEntity` | method |  |  | `0x1409FC320` | 0xfc5;0xfda;0xd |
| `OCCLUSION_OVERRIDE_SetOcclusion_ScriptEntity_AnyZone` | method |  |  | `0x1409FC6F0` | 0xfc5;0xfda;0xd |
| `OCCLUSION_SetOcclusion_AnyZone` | method |  |  | `0x1409FC0C0` | 0xfc5;0xd |
| `OCCLUSION_SetOcclusion_ScriptZone` | method |  |  | `0x1409FBDC0` | 0xfc5;0xd |
| `REVERB_OVERRIDE_SetAuxSend_Address` | method |  |  | `0x1409FB430` | 0xfc5;0xfe8;0xe;0x406;0xd |
| `REVERB_OVERRIDE_SetAuxSend_GameObject` | method |  |  | `0x1409FB8B0` | 0xfc5;0x3b;0xe;0x406;0xd |
| `REVERB_OVERRIDE_SetAuxSend_ScriptEntity` | method |  |  | `0x1409FAFF0` | 0xfc5;0xfda;0xe;0x406;0xd |
| `REVERB_SetAuxSend_ScriptZone` | method |  |  | `0x1409FAA40` | 0xfc5;0xe;0x406;0xd |
| `REVERB_SetNone` | method |  |  | `0x1409FADA0` | 0xfc5;0xe;0xd |
| `RegisterBusRedirectionToAddress` | method |  |  | `0x1409FDB30` | 0x406;0xfe8 |
| `RegisterBusRedirectionToScriptObject` | method |  |  | `0x1409FDDB0` | 0x406;0xfda |
| `UnregisterBusRedirection` | method |  |  | `0x1409FE030` | 0x406 |

### VECTOR (no class id, registrar `0x1405962F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Cross` | method |  |  | `0x1405983A0` | 0x19 |
| `Distance` | method |  |  | `0x140598640` | 0x19;0xd |
| `Dot` | method |  |  | `0x140598240` | 0x19;0xd |
| `GetW` | method |  |  | `0x140597780` | 0xd |
| `GetX` | method |  |  | `0x140597450` | 0xd |
| `GetY` | method |  |  | `0x140597560` | 0xd |
| `GetZ` | method |  |  | `0x140597670` | 0xd |
| `Normalize` | method |  |  | `0x140598100` |  |
| `Rotate` | method |  |  | `0x140597FB0` | 0x19 |
| `Scale` | method |  |  | `0x140597DA0` | 0x19 |
| `ScaleByFactor` | method |  |  | `0x140597EB0` | 0xd |
| `SetW` | method |  |  | `0x140597B90` | 0xd |
| `SetX` | method |  |  | `0x140597890` | 0xd |
| `SetY` | method |  |  | `0x140597990` | 0xd |
| `SetZ` | method |  |  | `0x140597A90` | 0xd |
| `Substract` | method |  |  | `0x140598500` | 0x19 |
| `Translate` | method |  |  | `0x140597C90` | 0x19 |
| `SetXYZ` | property |  |  |  | 0xd |
| `SetXYZW` | property |  |  |  | 0xd |

### MENU (0x10B0, registrar `0x14093CAF0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddAnimatedBitmapItem` | method |  |  | `0x14093E5D0` | 0x854;0x10 |
| `AddAnimatedBitmapItemPosition` | method |  |  | `0x14093E940` | 0x854;0x10;0xd |
| `AddBitmapItem` | method |  |  | `0x14093E000` | 0x854;0x10 |
| `AddBitmapItemPosition` | method |  |  | `0x14093E280` | 0x854;0x10;0xd |
| `AddItem` | method |  |  | `0x14093DB20` | 0x10 |
| `AddItemPosition` | method |  |  | `0x14093DD20` | 0x10;0xd |
| `AddItems` | method |  |  | `0x14093FC70` | 0x27 |
| `Clear` | method | 0 | 11 | `0x14093D970` |  |
| `GetCurrentItem` | method |  |  | `0x14093F730` | 0x10 |
| `Initialize` | method |  |  | `0x14093D5C0` | 0x1078;0xe;0x82e;0xd |
| `Run` | method |  |  | `0x14093F550` | 0xe |
| `SetBackgroundMaterial` | method |  |  | `0x14093F930` | 0x854 |
| `SetFontSizeOverride` | method |  |  | `0x14093F160` | 0xe |
| `SetNbColumns` | method |  |  | `0x14093EDA0` | 0xe |
| `SetNbLines` | method |  |  | `0x14093EF80` | 0xe |
| `SetPageDisplayOffset` | method |  |  | `0x14093F330` | 0xd |

### PHYSICS_CONTROLLER (0x07D8, registrar `0x1401CD600`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Create` | method |  |  | `0x1401CE8B0` | 0x1;0x7e0 |
| `CreateWithDefaultShape` | method |  |  | `0x1401CEB40` | 0x1 |
| `Enable` | method |  |  | `0x1401CDF50` | 0x1;0xb |
| `EnableAutomaticSimulation` | method |  |  | `0x1401CFA80` | 0x1;0xb |
| `EnableProxyImplementation` | method |  |  | `0x1401CF910` | 0x1;0xb |
| `EnableSimulation` | method |  |  | `0x1401CF010` | 0x1;0xb |
| `EnableSyncUpdate` | method |  |  | `0x1401D01B0` | 0x1;0xb |
| `Exist` | method |  |  | `0x1401CE180` | 0x1;0xb |
| `GetShape` | method |  |  | `0x1401CF660` | 0x1;0x7e0 |
| `RescaleShape` | method |  |  | `0x1401CF490` | 0x1 |
| `SetGravityFactor` | method |  |  | `0x1401CF230` | 0x1;0xd |
| `SetLayer` | method |  |  | `0x1401CE630` | 0x1;0x10 |
| `SetMaxSlope` | method |  |  | `0x1401CED80` | 0x1;0xd |
| `SetShape` | method |  |  | `0x1401CE370` | 0x1;0x7e0 |
| `SetShapeHeight` | method |  |  | `0x1401CFF30` | 0x1;0xd |
| `SetShapeRadius` | method |  |  | `0x1401CFCB0` | 0x1;0xd |

### PHYSICS_SHAPE (0x07E0, registrar `0x1401BF370`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x1401BFE10` |  |
| `SetAsAxisAlignedBox` | method |  |  | `0x1401C22B0` | 0xd |
| `SetAsBox` | method |  |  | `0x1401C1FB0` |  |
| `SetAsDoubleVerticalCapsule` | method |  |  | `0x1401C0FE0` | 0xd |
| `SetAsOrientedBox` | method |  |  | `0x1401C26D0` | 0xd |
| `SetAsSphere` | method |  |  | `0x1401C1D80` |  |
| `SetAsTripleVerticalCapsule` | method |  |  | `0x1401C1320` | 0xd |
| `SetAsVerticalCapsule` | method |  |  | `0x1401C0620` |  |
| `SetAsVerticalCapsuleWithOffset` | method |  |  | `0x1401C08E0` |  |
| `SetAsVerticalConeCylinder` | method |  |  | `0x1401C16F0` |  |
| `SetAsVerticalConeCylinderWithDoubleRadius` | method |  |  | `0x1401C0C00` |  |
| `SetAsVerticalConeCylinderWithOffset` | method |  |  | `0x1401C1A00` |  |
| `SetAsWallClimbShape` | method |  |  | `0x1401BFFC0` |  |
| `SetAsWallClimbShapeWithOffset` | method |  |  | `0x1401C02A0` |  |
| `SetMaterial` | method |  |  | `0x1401C2C00` | 0x85e |

### THOUGHT_LIST_CONTROLLER (0x123D, registrar `0x140B58690`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnDisabled` | method |  |  | `0x140131250` |  |
| `OnEnabled` | method |  |  | `0x140131250` |  |
| `OnNotifiedObjectiveStateChanged` | method |  |  | `0x140131250` | 0xe |
| `OnNotifiedTaskStateChanged` | method |  |  | `0x140131250` | 0xe |
| `OnObjectiveStateChanged` | method |  |  | `0x140131250` | 0xe |
| `OnTaskStateChanged` | method |  |  | `0x140131250` | 0xe |
| `OnThoughtAdded` | method |  |  | `0x140131250` |  |
| `OnThoughtHidden` | method |  |  | `0x140131250` |  |
| `OnThoughtInstanceUIEvent` | method |  |  | `0x140131250` | 0x10;0x405 |
| `OnThoughtRemoved` | method |  |  | `0x140131250` |  |
| `OnThoughtShown` | method |  |  | `0x140131250` |  |
| `OnThoughtStarted` | method |  |  | `0x140131250` |  |
| `OnThoughtStopped` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140B58F70` |  |
| `Stop` | method | 0 | 242 | `0x140B59120` |  |

### UI_MENU (0x4651, registrar `0x140BBA3C0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Activate` | method |  |  | `0x140BBC6D0` |  |
| `CallFunction` | method |  |  | `0x140BBAA90` | 0x10 |
| `CallFunctionAdvanced` | method |  |  | `0x140BBACC0` | 0x405 |
| `Deactivate` | method |  |  | `0x140BBC870` |  |
| `GetUIVariableFloat` | method |  |  | `0x140BBB6B0` | 0x10;0xd |
| `GetUIVariableInteger` | method |  |  | `0x140BBB1E0` | 0x10;0xe |
| `GetUIVariableString` | method |  |  | `0x140BBBBC0` | 0x10 |
| `Set2DAnchor` | method |  |  | `0x140BBC2C0` | 0xd |
| `Set2DOffset` | method |  |  | `0x140BBC0B0` | 0xd |
| `Set2DScale` | method |  |  | `0x140BBC300` | 0xd |
| `SetForeground` | method |  |  | `0x140BBC4E0` | 0xb |
| `SetUIVariableFloat` | method |  |  | `0x140BBB450` | 0x10;0xd |
| `SetUIVariableInteger` | method |  |  | `0x140BBAF80` | 0x10;0xe |
| `SetUIVariableString` | method |  |  | `0x140BBB930` | 0x10 |
| `WaitForScriptKill` | method |  |  | `0x140BBBF00` | 0xd |

### DEBUG_HUD (0x4268, registrar `0x1402F74A0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetDisplayFramerate` | method |  |  | `0x1402F8330` |  |
| `GetDisplayFramerateGraph` | method |  |  | `0x1402F85E0` |  |
| `GetEnableKperspective` | method |  |  | `0x1402F8B50` |  |
| `GetEnableSafeZone` | method |  |  | `0x1402F8890` |  |
| `SelectGameObjectFromGuid` | method |  |  | `0x1402F8CB0` |  |
| `SelectMenuEntry` | method |  |  | `0x1402F7CD0` |  |
| `SetDebugScreen` | method |  |  | `0x1402F7B80` | 0x10 |
| `SetDisplayFramerate` | method |  |  | `0x1402F81D0` |  |
| `SetDisplayFramerateGraph` | method |  |  | `0x1402F8480` |  |
| `SetEnableKperspective` | method |  |  | `0x1402F89F0` |  |
| `SetEnableSafeZone` | method |  |  | `0x1402F8730` |  |
| `SetEnumValue` | method |  |  | `0x1402F7EA0` |  |
| `SetItemBoolValue` | method |  |  | `0x1402F8E40` |  |
| `ToggleDebugScreen` | method |  |  | `0x1402F80A0` |  |

### SCRIPT_OBJECT (0x0FA5, registrar `0x140898DA0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AttachCharacter` | method |  |  | `0x14089AE70` | 0xfa6 |
| `AttachObject` | method |  |  | `0x14089B0B0` | 0xfa5 |
| `DetachCharacter` | method |  |  | `0x14089B2F0` | 0xfa6 |
| `DetachObject` | method |  |  | `0x14089B560` | 0xfa5 |
| `GetBlockSilhouette` | method |  |  | `0x14089B970` | 0xb |
| `GetCatalog` | method | 0 | 24 | `0x140899BC0` | 0x3 |
| `GetCloned` | method |  |  | `0x14089A790` | 0xb |
| `GetCurrentQdTransform` | method |  |  | `0x14089A460` | 0x810 |
| `SetBlockSilhouette` | method |  |  | `0x14089B7E0` | 0xb |
| `SetCatalog` | method |  |  | `0x140899980` | 0x3 |
| `SetCloned` | method |  |  | `0x14089A600` | 0xb |
| `SetCurrentEntityCatalog` | method |  |  | `0x140899730` | 0x89f |
| `SetCurrentQdTransform` | method |  |  | `0x140899EB0` | 0x810 |
| `SetMatchingQdTransform` | method |  |  | `0x14089A0E0` | 0x10;0xe;0xb |

### TUS_DATA (0x1218, registrar `0x14082DD70`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x14082FAA0` |  |
| `DecrementInt` | method |  |  | `0x14082F670` | 0xe |
| `FlushToFile` | method |  |  | `0x14082FC40` | 0x10 |
| `FlushToGameObject` | method |  |  | `0x1408300D0` | 0x3b |
| `GetBool` | method |  |  | `0x14082E780` | 0xe;0xb |
| `GetFloat` | method |  |  | `0x14082F110` | 0xe;0xd |
| `GetInt` | method |  |  | `0x14082EC50` | 0xe |
| `IncrementInt` | method |  |  | `0x14082F3D0` | 0xe |
| `InitFromGameObject` | method |  |  | `0x14082FE40` | 0x3b |
| `Output` | method |  |  | `0x14082F910` |  |
| `SetBool` | method |  |  | `0x14082E570` | 0xe;0xb |
| `SetFloat` | method |  |  | `0x14082EF10` | 0xe;0xd |
| `SetInt` | method |  |  | `0x14082EA50` | 0xe |
| `UpdateWorldValues` | method |  |  | `0x140830360` | 0x1218 |

### UI_MENU_ENTITY (0x1243, registrar `0x1408E1700`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Get3D` | method |  |  | `0x1408E30A0` |  |
| `GetDepthOverwriteAlphaFactor` | method |  |  | `0x1408E38D0` | 0xd |
| `GetRenderedAfterPostProcess` | method |  |  | `0x1408E34E0` |  |
| `Init` | method | 0 | 10 | `0x1408E1F00` |  |
| `IsAnimationPlaying` | method |  |  | `0x1408E28F0` | 0xfef;0xb |
| `PushAnimation` | method |  |  | `0x1408E2310` | 0xfef |
| `RemoveAllAnimations` | method |  |  | `0x1408E2730` |  |
| `RemoveAnimation` | method |  |  | `0x1408E2520` | 0xfef |
| `Set3D` | method |  |  | `0x1408E2EC0` | 0xb |
| `SetDepthOverwriteAlphaFactor` | method |  |  | `0x1408E36F0` | 0xd |
| `SetHeightFactor` | method |  |  | `0x1408E2CF0` | 0xd |
| `SetRenderedAfterPostProcess` | method |  |  | `0x1408E32B0` | 0xb |
| `SetUIMenuInstance` | method |  |  | `0x1408E20D0` | 0x4651 |
| `SetWidthFactor` | method |  |  | `0x1408E2B20` | 0xd |
| `SetQuadRotation` | property |  |  |  | 0xd |

### ZONE_SHAPE_BOX (0x108D, registrar `0x1408D4E40`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetDepth` | method |  |  | `0x1408D6DA0` |  |
| `GetHeight` | method |  |  | `0x1408D69C0` |  |
| `GetPoint1` | method |  |  | `0x1408D72F0` |  |
| `GetPoint2` | method |  |  | `0x1408D7860` |  |
| `GetPoint3` | method |  |  | `0x1408D7DD0` |  |
| `GetPoint4` | method |  |  | `0x1408D8350` |  |
| `GetWidth` | method |  |  | `0x1408D63E0` |  |
| `SetDepth` | method |  |  | `0x1408D6B90` |  |
| `SetHeight` | method |  |  | `0x1408D65B0` |  |
| `SetPoint1` | method |  |  | `0x1408D6F70` |  |
| `SetPoint2` | method |  |  | `0x1408D74F0` |  |
| `SetPoint3` | method |  |  | `0x1408D7A60` |  |
| `SetPoint4` | method |  |  | `0x1408D7FD0` |  |
| `SetWidth` | method |  |  | `0x1408D61D0` | 0xd |

### DICTIONARY (0x0405, registrar `0x140691C80`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x140692340` |  |
| `FlushToFile` | method |  |  | `0x1406926D0` |  |
| `GetBoolForKey` | method |  |  | `0x140692B60` |  |
| `GetFloatForKey` | method |  |  | `0x140693620` |  |
| `GetIntForKey` | method |  |  | `0x1406930D0` |  |
| `GetStringForKey` | method |  |  | `0x140693BA0` |  |
| `GetStringUTF8ForKey` | method |  |  | `0x140694290` |  |
| `Output` | method |  |  | `0x1406924F0` |  |
| `SetBoolForKey` | method |  |  | `0x1406928F0` |  |
| `SetFloatForKey` | method |  |  | `0x1406933D0` |  |
| `SetIntForKey` | method |  |  | `0x140692E80` |  |
| `SetStringForKey` | method |  |  | `0x140693920` |  |
| `SetStringUTF8ForKey` | method |  |  | `0x140693F40` |  |

### FINALIZE_MANAGER (0x08B0, registrar `0x1401651F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ClearFinalizeData` | method |  |  | `0x140165BB0` | 0xd |
| `GetColorGrading` | method |  |  | `0x140165CA0` | 0x8b2 |
| `GetGrain` | method |  |  | `0x140166380` | 0x8b2 |
| `PopFinalizeData` | method |  |  | `0x140165AC0` | 0xd |
| `PushFinalizeData` | method |  |  | `0x140165930` | 0x8b2;0xd |
| `SetColorGradingMire` | method |  |  | `0x140166290` | 0xe |
| `SetColorGradingScope` | method |  |  | `0x1401661A0` | 0xe |
| `SetDisplayScope` | method |  |  | `0x140166000` | 0xb |
| `SetEnableColorGrading` | method |  |  | `0x140165E60` | 0xb |
| `SetEnableEdition` | method |  |  | `0x140165D90` | 0xb |
| `SetFinalizeData` | method |  |  | `0x1401657A0` | 0x8b2;0xd |
| `SetStreamColorGrading` | method |  |  | `0x1401660D0` | 0xb |
| `SetStreamScope` | method |  |  | `0x140165F30` | 0xb |

### SCRIPT_ENTITY_CONTROLLER_PLAY_CATT (0x10E3, registrar `0x140773780`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Blend` | method |  |  | `0x140776430` |  |
| `Cancel` | method |  |  | `0x1407767C0` |  |
| `Finish` | method |  |  | `0x140776600` |  |
| `OnBlend` | method |  |  | `0x140131250` | 0xd |
| `OnCancel` | method |  |  | `0x140131250` | 0xd |
| `OnCancelled` | method |  |  | `0x140131250` |  |
| `OnFinish` | method |  |  | `0x140131250` |  |
| `OnInterrupted` | method |  |  | `0x140131250` |  |
| `OnPlay` | method |  |  | `0x140131250` |  |
| `OnScore` | method |  |  | `0x140131250` | 0xd |
| `OnSequence` | method |  |  | `0x140131250` | 0x10c0;0x1197;0xe |
| `OnTarget` | method |  |  | `0x140131250` |  |
| `Play` | method |  |  | `0x140776260` |  |
| `AddAnimation` | property |  |  |  | 0x7f1;0xfe8;0x10;0xb |
| `AddSequence` | property |  |  |  | 0x10c0;0xfe8;0x10;0xb |

### CAMERA_SYSTEM_BANK (0x109E, registrar `0x140B1A690`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ApplySpecificBehavior` | method |  |  | `0x140B1E610` | 0x10 |
| `Attach` | method | 3 | 827 | `0x140B1DE50` |  |
| `Detach` | method |  |  | `0x140B1DFF0` |  |
| `ForceRetriggerEntities` | method |  |  | `0x140B1DAB0` |  |
| `GetCurrentBehavior` | method |  |  | `0x140B1E330` | 0x1067 |
| `Hide` | method | 0 | 3220 | `0x140B1D6E0` |  |
| `LoadFromXml` | method |  |  | `0x140B1DC50` | 0x10 |
| `SetAlias` | method | 3 | 4 | `0x140B1D220` | 0x10;0xfda |
| `SetFullBodyAliases` | method |  |  | `0x140B1CF80` | 0x10;0xfda |
| `SetTriggeringEntity` | method |  |  | `0x140B1D880` | 0xfda |
| `Show` | method | 0 | 3556 | `0x140B1D540` |  |
| `SkipQuickScriptInit` | method |  |  | `0x140B1E190` |  |
| `InitBehavior` | property |  |  |  | 0x1067 |
| `InitModifier` | property |  |  |  | 0x1067 |

### GAMEPLAY_GRID_EVENT_CONTROLLER (0x11D0, registrar `0x140A81380`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnGridDisabled` | method |  |  | `0x140131250` |  |
| `OnGridEnabled` | method |  |  | `0x140131250` |  |
| `OnGridFadeIn` | method |  |  | `0x140131250` |  |
| `OnGridFadeOut` | method |  |  | `0x140131250` |  |
| `OnItemFocusIn` | method |  |  | `0x140131250` | 0x11d1 |
| `OnItemFocusOut` | method |  |  | `0x140131250` | 0x11d1 |
| `OnItemLocalizeIn` | method |  |  | `0x140131250` | 0x11d1 |
| `OnItemLocalizeOut` | method |  |  | `0x140131250` | 0x11d1 |
| `OnItemRegistered` | method |  |  | `0x140131250` | 0x11d1 |
| `OnItemUnregistered` | method |  |  | `0x140131250` | 0x11d1 |
| `Start` | method | 0 | 200 | `0x140A81BD0` |  |
| `Stop` | method | 0 | 242 | `0x140A81D90` |  |

### GC_GUI_2D (no class id, registrar `0x1407D0200`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `CallFunction` | method |  |  | `0x14078D790` |  |
| `CallFunctionAdvanced` | method |  |  | `0x14078D7D0` |  |
| `CallFunctionWithVariables` | method |  |  | `0x14078D7E0` |  |
| `GetVariableFloat` | method | 1 | 15 | `0x14078D810` |  |
| `GetVariableInteger` | method |  |  | `0x14078D7F0` |  |
| `GetVariableString` | method | 1 | 1 | `0x14078D830` |  |
| `SetAlpha` | method |  |  | `0x14078D8A0` |  |
| `SetOffset` | method |  |  | `0x14078D880` |  |
| `SetScale` | method |  |  | `0x14078D890` |  |
| `SetVariableFloat` | method | 2 | 90 | `0x14078D820` |  |
| `SetVariableInteger` | method |  |  | `0x14078D800` |  |
| `SetVariableString` | method |  |  | `0x14078D840` |  |

### GC_GUI_3D (no class id, registrar `0x1407D2500`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `CallFunction` | method |  |  | `0x14078F200` |  |
| `CallFunctionAdvanced` | method |  |  | `0x14078F240` |  |
| `CallFunctionWithVariables` | method |  |  | `0x14078F250` |  |
| `GetVariableFloat` | method | 1 | 15 | `0x14078F280` |  |
| `GetVariableInteger` | method |  |  | `0x14078F260` |  |
| `GetVariableString` | method | 1 | 1 | `0x14078F2A0` |  |
| `SetAlpha` | method |  |  | `0x14078F310` |  |
| `SetFreezeTransform` | method |  |  | `0x14078F300` |  |
| `SetScale` | method |  |  | `0x14078F2F0` |  |
| `SetVariableFloat` | method | 2 | 90 | `0x14078F290` |  |
| `SetVariableInteger` | method |  |  | `0x14078F270` |  |
| `SetVariableString` | method |  |  | `0x14078F2B0` |  |

### PHYSICS_RAGDOLL (0x0814, registrar `0x1401D2830`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AllowRootSimulation` | method |  |  | `0x1401D39D0` | 0x1;0xb |
| `Create` | method |  |  | `0x1401D3380` | 0x1 |
| `Enable` | method |  |  | `0x1401D2F60` | 0x1;0xb |
| `EnableDebugDisplay` | method |  |  | `0x1401D3BF0` | 0x1;0xb |
| `EnableSimulation` | method |  |  | `0x1401D37B0` | 0x1;0xb |
| `EnableSoftKeyframe` | method |  |  | `0x1401D3E10` | 0x1;0xb |
| `EnableSoftKeyframeDebugDisplay` | method |  |  | `0x1401D4480` | 0x1;0xb |
| `Exist` | method |  |  | `0x1401D3190` | 0x1;0xb |
| `SetGravityFactor` | method |  |  | `0x1401D4250` | 0x1;0xd |
| `SetLayer` | method |  |  | `0x1401D3560` | 0x1;0x10 |
| `SetMaterial` | method |  |  | `0x1401D46A0` | 0x1;0x85e |
| `SetSoftKeyframeStrength` | method |  |  | `0x1401D4030` | 0x1;0xd |

### SCRIPT_TIMER (0x0FED, registrar `0x140704C40`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ForceFinish` | method | 0 | 26 | `0x140706160` |  |
| `OnFinish` | method |  |  | `0x140131250` |  |
| `Pause` | method | 0 | 233 | `0x140705DA0` |  |
| `Preload` | method |  |  | `0x140706350` |  |
| `PreloadInHighDef` | method |  |  | `0x140706500` |  |
| `Resume` | method | 0 | 242 | `0x140705F80` |  |
| `Start` | method | 0 | 200 | `0x1407057B0` |  |
| `StartForLoop` | method |  |  | `0x140705B90` |  |
| `StartImmediate` | method |  |  | `0x140705990` |  |
| `StopAll` | method |  |  | `0x140705D60` |  |
| `StopScript` | method | 0 | 102 | `0x140706C50` |  |
| `Unload` | method |  |  | `0x1407066B0` |  |

### LIVE_STREAMING_SERVICE (0x1214, registrar `0x1408293F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddSocialCommand` | method |  |  | `0x140829F70` | 0xe;0x10 |
| `ClearSocialCommands` | method |  |  | `0x14082A280` |  |
| `Create` | method |  |  | `0x140829890` |  |
| `Destroy` | method |  |  | `0x140829960` |  |
| `Enable` | method |  |  | `0x1408299D0` | 0xb |
| `IsEnabled` | method |  |  | `0x140829AC0` | 0xb |
| `IsPermitted` | method |  |  | `0x140829CA0` | 0xb |
| `IsServerSideRecordingPermitted` | method |  |  | `0x140829E80` | 0xb |
| `Permit` | method |  |  | `0x140829BB0` | 0xb |
| `PermitServerSideRecording` | method |  |  | `0x140829D90` | 0xb |
| `RemoveSocialCommand` | method |  |  | `0x14082A140` | 0xe |

### TRAFFIC_VEHICLE_EVENT_CONTROLLER (0x1094, registrar `0x140CA68F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnStart` | method |  |  | `0x140131250` |  |
| `OnVehicleDespawn` | method |  |  | `0x140131250` | 0x121f |
| `OnVehicleEmergencyBrake` | method |  |  | `0x140131250` | 0x121f;0xe |
| `OnVehiclePark` | method |  |  | `0x140131250` | 0x121f;0xe |
| `OnVehicleParkRestart` | method |  |  | `0x140131250` | 0x121f;0xe |
| `OnVehicleSpawn` | method |  |  | `0x140131250` | 0x121f |
| `OnVehicleStart` | method |  |  | `0x140131250` | 0x121f |
| `OnVehicleStop` | method |  |  | `0x140131250` | 0x121f |
| `OnVehicleStuck` | method |  |  | `0x140131250` | 0x121f;0xe |
| `Start` | method | 0 | 200 | `0x140CA7240` |  |
| `Stop` | method | 0 | 242 | `0x140CA7400` |  |

### VIEWPORT (0x07F0, registrar `0x14016CCF0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetDefaultLighting` | method |  |  | `0x14016D7D0` | 0xb |
| `GetDisplayBoundingBoxes` | method |  |  | `0x14016E690` | 0xb |
| `GetPostProcessing` | method |  |  | `0x14016DF30` | 0xb |
| `GetShadows` | method |  |  | `0x14016DB80` | 0xb |
| `GetWireframe` | method |  |  | `0x14016E2E0` | 0xb |
| `SetActiveCameraInst` | method |  |  | `0x14016D2D0` | 0x7d7 |
| `SetDefaultLighting` | method |  |  | `0x14016D5E0` | 0xb |
| `SetDisplayBoundingBoxes` | method |  |  | `0x14016E4A0` | 0xb |
| `SetPostProcessing` | method |  |  | `0x14016DD40` | 0xb |
| `SetShadows` | method |  |  | `0x14016D990` | 0xb |
| `SetWireframe` | method |  |  | `0x14016E0F0` | 0xb |

### WAIT_IN_LINE_CONTROLLER (0x36B1, registrar `0x140C44590`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Available` | method |  |  | `0x140C45040` |  |
| `Busy` | method |  |  | `0x140C45200` |  |
| `Done` | method |  |  | `0x140C44E60` |  |
| `OnArriving` | method |  |  | `0x140131250` |  |
| `OnFreeSpot` | method |  |  | `0x140131250` | 0xe |
| `OnFull` | method |  |  | `0x140131250` |  |
| `OnHurryUp` | method |  |  | `0x140131250` |  |
| `OnReady` | method |  |  | `0x140131250` |  |
| `OnWait` | method |  |  | `0x140131250` | 0xe |
| `Placed` | method |  |  | `0x140C453C0` |  |
| `Start` | method | 0 | 200 | `0x140C44CA0` |  |

### ANIMATION_OPTIONS (0x0892, registrar `0x1403CBF40`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `DisplayAnimationPoses` | method |  |  | `0x1403CC540` |  |
| `DisplayBoneLock` | method |  |  | `0x1403CC620` |  |
| `DisplayCanDebug` | method |  |  | `0x1403CC7E0` |  |
| `DisplayInvisiblePlanes` | method |  |  | `0x1403CC380` |  |
| `DisplayMagneticPathConstraints` | method |  |  | `0x1403CC460` |  |
| `DisplayMotionKitCommands` | method |  |  | `0x1403CC2A0` | 0xb |
| `DisplayPoseValidityCheck` | method |  |  | `0x1403CC700` |  |
| `EnableOptiLodHierarchy` | method |  |  | `0x1403CC9A0` |  |
| `EnableOptiLodMograph` | method |  |  | `0x1403CCA70` |  |
| `EnableRemoteDebugging` | method |  |  | `0x1403CC8C0` |  |

### LOCALIZATION_CONTAINER (0x03F8, registrar `0x14069CC00`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddSoundData` | method |  |  | `0x14069D5B0` | 0x10 |
| `AddStringAnsi` | method |  |  | `0x14069D290` | 0x10 |
| `GetFlowDialog` | method |  |  | `0x14069D610` | 0x10;0x3f2 |
| `GetSoundData` | method |  |  | `0x14069D610` | 0x10;0x3f2 |
| `GetStringAnsi` | method |  |  | `0x14069D2F0` | 0x10 |
| `GetStringUTF8` | method |  |  | `0x14069DA00` | 0x10 |
| `InitWithAllLanguages` | method |  |  | `0x14069D220` |  |
| `SetSoundData` | method |  |  | `0x14069D770` | 0x10;0x3f2 |
| `SetStringAnsi` | method |  |  | `0x14069D460` | 0x10 |
| `SetStringUTF8` | method |  |  | `0x14069DE40` | 0x10 |

### PHYSICS_BODY (0x07DB, registrar `0x1401C4980`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Create` | method |  |  | `0x1401C58E0` | 0x1;0x7e0 |
| `Enable` | method |  |  | `0x1401C5030` | 0x1;0xb |
| `EnableSimulation` | method |  |  | `0x1401C5470` | 0x1;0xb |
| `Exist` | method |  |  | `0x1401C5270` | 0x1;0xb |
| `Overlap` | method |  |  | `0x1401C6070` | 0x1;0xb |
| `SetGravityFactor` | method |  |  | `0x1401C5690` | 0x1;0xd |
| `SetLayer` | method |  |  | `0x1401C6360` | 0x1;0x10 |
| `SetMaterial` | method |  |  | `0x1401C5DD0` | 0x1;0x85e |
| `SetShape` | method |  |  | `0x1401C65E0` | 0x1;0x7e0 |
| `SetStatic` | method |  |  | `0x1401C5B70` | 0x1;0xb |

### RAIN_GLOBALS (0x08AD, registrar `0x140231100`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetRainDropsRateStickingPowerRange` | method |  |  | `0x140238EC0` | 0xd |
| `SetRainFlowsRateSlidingPowerRange` | method |  |  | `0x1402390C0` | 0xd |
| `SetRainFlowsRateStickingAtTailsPowerRange` | method |  |  | `0x1402392C0` | 0xd |
| `SetRainFlowsRateStickingPowerRange` | method |  |  | `0x1402394C0` | 0xd |
| `SetRainOrSnowFactor` | method |  |  | `0x1402385C0` | 0xd |
| `SetRainPower` | method |  |  | `0x140238400` | 0xd |
| `SetRainRipplesDropletPowerRange` | method |  |  | `0x140238CC0` |  |
| `SetRainWaterLevel` | method |  |  | `0x140238B00` |  |
| `SetRainWetProgress` | method |  |  | `0x140238940` |  |
| `SetSnowLevel` | method |  |  | `0x140238780` | 0xd |
| `SetRainDropsAbsorption` | property |  |  |  | 0xd |
| `SetRainDropsSharpness` | property |  |  |  | 0xd |
| `SetRainFlowsDropletPowerRange` | property |  |  |  | 0xd |

### RETICLE (0x0FFE, registrar `0x140B3DD80`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x140B3E7E0` |  |
| `SetActive` | method | 1 | 5862 | `0x140B3E5E0` | 0xb |
| `UICallFunction` | method |  |  | `0x140B3E980` | 0x10 |
| `UICallFunctionAdvanced` | method |  |  | `0x140B3EBB0` | 0x10;0x405 |
| `UIGetVariableFloat` | method |  |  | `0x140B3F5F0` | 0x10;0xd |
| `UIGetVariableInteger` | method |  |  | `0x140B3F0E0` | 0x10;0xe |
| `UIGetVariableString` | method |  |  | `0x140B3FB60` | 0x10 |
| `UISetVariableFloat` | method |  |  | `0x140B3F390` | 0x10;0xd |
| `UISetVariableInteger` | method |  |  | `0x140B3EE80` | 0x10;0xe |
| `UISetVariableString` | method |  |  | `0x140B3F8B0` | 0x10 |

### SCRIPT_ENTITY_CONTAINER (0x0FF9, registrar `0x1408E6970`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddCameraSystemBank` | method |  |  | `0x1408E9E50` | 0x109e |
| `AddCameraSystemBankToViewport` | method |  |  | `0x1408EA110` | 0x109e;0xe |
| `AddEntity` | method |  |  | `0x1408E94E0` | 0xfda |
| `AddEntityAndTeleportToAddress` | method |  |  | `0x1408EB9B0` | 0xfda;0xfe8 |
| `AddEntityAndTeleportToEntity` | method |  |  | `0x1408EB670` | 0xfda |
| `AddSubEntity` | method |  |  | `0x1408E9980` | 0xfda |
| `ForceAllScriptZonesFilter` | method |  |  | `0x1408EA690` | 0xfda |
| `RemoveCameraSystemBank` | method |  |  | `0x1408EA400` | 0x109e |
| `RemoveEntity` | method |  |  | `0x1408E9710` | 0xfda |
| `RemoveSubEntity` | method |  |  | `0x1408E9BA0` | 0xfda |

### SEQUENCE_TOOLS (0x11A4, registrar `0x1407CE810`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ClearMainEntity` | method |  |  | `0x1407CFA10` |  |
| `ClearMparRefEntity` | method |  |  | `0x1407CFC50` |  |
| `FadeInAllAnimatedCharacters` | method |  |  | `0x1407CF650` | 0x1197;0xe |
| `IsMparPlaying` | method |  |  | `0x1407CF7D0` | 0xb |
| `PauseSequences` | method |  |  | `0x1407CEDD0` | 0x23 |
| `PauseSequencesForAutomations` | method |  |  | `0x1407CEFF0` | 0x23 |
| `ResumeSequences` | method |  |  | `0x1407CF210` | 0x23 |
| `SetMainEntity` | method |  |  | `0x1407CF8B0` | 0xfda |
| `SetMparRefEntity` | method |  |  | `0x1407CFAF0` | 0xfda |
| `StopSequences` | method |  |  | `0x1407CF430` | 0x23 |

### VARIABLE_CONNECTOR_CONTROLLER (no class id, registrar `0x1404D9400`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `InternalStart` | method |  |  | `0x1404D9E10` | 0x2f;0xb |
| `OnInstanciated` | method |  |  | `0x140131250` | 0x2f |
| `OnPaused` | method |  |  | `0x140131250` | 0x2f |
| `OnResumed` | method |  |  | `0x140131250` | 0x2f |
| `OnStarted` | method |  |  | `0x140131250` | 0x2f |
| `OnStopped` | method |  |  | `0x140131250` | 0x2f |
| `Pause` | method | 0 | 233 | `0x1404DA0F0` |  |
| `Resume` | method | 0 | 242 | `0x1404DA320` |  |
| `Start` | method | 0 | 200 | `0x1404D9A90` |  |
| `Stop` | method | 0 | 242 | `0x1404D9C50` |  |

### ZONE_SHAPE_ABC (0x108C, registrar `0x1408D1EF0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetAperture` | method |  |  | `0x1408D2460` |  |
| `GetDirection` | method |  |  | `0x1408D2840` |  |
| `GetLocalPosition` | method |  |  | `0x1408D3270` | 0x19 |
| `GetLocalRotation` | method |  |  | `0x1408D3660` | 0x12 |
| `Hide` | method | 0 | 3220 | `0x1408D2DD0` |  |
| `SetAperture` | method |  |  | `0x1408D2630` | 0xd |
| `SetDirection` | method |  |  | `0x1408D2A10` |  |
| `SetLocalPosition` | method |  |  | `0x1408D3460` | 0x19 |
| `SetLocalRotation` | method |  |  | `0x1408D3840` | 0x12 |
| `Show` | method | 0 | 3556 | `0x1408D2C40` |  |

### ACTION3D_CONTROLLER (0x1229, registrar `0x140880B20`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnCanceled` | method |  |  | `0x140131250` | 0x1236 |
| `OnDone` | method |  |  | `0x140131250` | 0x1236 |
| `OnInit` | method |  |  | `0x140131250` |  |
| `OnInteractive` | method |  |  | `0x140131250` |  |
| `OnNotInteractive` | method |  |  | `0x140131250` |  |
| `OnStarted` | method |  |  | `0x140131250` | 0x1236 |
| `OnUnregistered` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x1408811A0` |  |
| `Stop` | method | 0 | 242 | `0x140881350` |  |

### CONTROLLER_ENTITY_GOTO_ABC (0x0FD2, registrar `0x140762B80`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Drop` | method |  |  | `0x140763620` |  |
| `GetCheckDestinationValid` | method |  |  | `0x1407637E0` | 0xb |
| `OnArrival` | method |  |  | `0x140131250` |  |
| `OnBlend` | method |  |  | `0x140131250` |  |
| `OnDestinationInvalid` | method |  |  | `0x140131250` |  |
| `OnPathFindError` | method |  |  | `0x140131250` |  |
| `OnPreempted` | method |  |  | `0x140131250` |  |
| `SetCheckDestinationValid` | method |  |  | `0x1407639C0` | 0xb |
| `Start` | method | 0 | 200 | `0x140763460` |  |

### GATHERING_CONTROLLER (0x36B5, registrar `0x140C35E30`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnArrival` | method |  |  | `0x140131250` |  |
| `OnFull` | method |  |  | `0x140131250` |  |
| `OnImprove` | method |  |  | `0x140131250` |  |
| `OnReadyToImprove` | method |  |  | `0x140131250` |  |
| `OnRelease` | method |  |  | `0x140131250` |  |
| `RequestRelease` | method |  |  | `0x140C36560` |  |
| `SetAvailable` | method |  |  | `0x140C36910` |  |
| `SetBusy` | method |  |  | `0x140C36730` |  |
| `Start` | method | 0 | 200 | `0x140C363A0` |  |

### LIGHT_ABC (0x082C, registrar `0x140270B00`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetCastShadow` | method |  |  | `0x1402726B0` | 0xb |
| `SetColor` | method |  |  | `0x140272EA0` |  |
| `SetIntensity` | method |  |  | `0x140273080` |  |
| `SetRadius` | method |  |  | `0x140273270` |  |
| `SetShadowBlurRadius` | method |  |  | `0x140273460` |  |
| `SetShadowResolutionMax` | method |  |  | `0x140273640` |  |
| `SetShadowScattering` | method |  |  | `0x140272AC0` |  |
| `SetUsePCSSShadow` | method |  |  | `0x1402728B0` |  |
| `Switch` | method |  |  | `0x140272CA0` |  |

### SCRIPT_ENTITY_CONTROLLER_SEE_ENTITY (0x10F1, registrar `0x14077EB00`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnGainAutoDetection` | method |  |  | `0x140131250` | 0xfda |
| `OnGainProxyDetection` | method |  |  | `0x140131250` | 0xfda |
| `OnGainVisibility` | method |  |  | `0x140131250` | 0xfda |
| `OnLoseAutoDetection` | method |  |  | `0x140131250` | 0xfda |
| `OnLoseMainFocus` | method |  |  | `0x140131250` | 0xfda |
| `OnLoseProxyDetection` | method |  |  | `0x140131250` | 0xfda |
| `OnLoseVisibility` | method |  |  | `0x140131250` | 0xfda |
| `OnNewMainFocus` | method |  |  | `0x140131250` | 0xfda |
| `Start` | method | 0 | 200 | `0x14077F810` |  |

### SEQUENCE (0x10C0, registrar `0x140718B50`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `BuildArrivalPoseByAlias` | method |  |  | `0x14071C870` | 0x119d;0x10;0xd |
| `BuildArrivalPoseGeneric` | method |  |  | `0x14071C020` | 0x119d;0xfda;0xd |
| `BuildArrivalPoseWithAliasDatabaseGeneric` | method |  |  | `0x14071CE50` | 0x119d;0xfda;0x1198;0xd |
| `BuildStartAddressByAlias` | method |  |  | `0x14071C2F0` | 0xfe8;0x10;0xd |
| `BuildStartAddressGeneric` | method |  |  | `0x14071BD50` | 0xfe8;0xfda;0xd |
| `BuildStartAddressWithAliasDatabaseGeneric` | method |  |  | `0x14071CB10` | 0xfe8;0xfda;0x1198;0xd |
| `Instantiate` | method |  |  | `0x14071D180` | 0x1198;0x1197 |
| `InstantiateUsingObjectScope` | method |  |  | `0x14071D3E0` | 0x1198;0x3b;0x1197 |
| `ReadFromFile` | method |  |  | `0x14071C5A0` | 0x10 |
| `BuildArrivalPose` | property |  |  |  | 0x119d;0xd |
| `BuildArrivalPoseWithAliasDatabase` | property |  |  |  | 0x119d;0x1198;0xd |
| `BuildStartAddress` | property |  |  |  | 0xfe8;0xd |
| `BuildStartAddressWithAliasDatabase` | property |  |  |  | 0xfe8;0x1198;0xd |
| `GetUserActionFailureContext` | property |  |  |  | 0xd |
| `MPARUnactivateAll` | property |  |  |  | 0x1078 |
| `MuteDialogs` | property |  |  |  | 0xb |
| `OnScriptTopSequence` | property |  |  |  | 0x10;0xb |
| `ReactivateAutomatedMPAR` | property |  |  |  | 0x1078 |
| `SetAutomationsBlocked` | property |  |  |  | 0xb |
| `SetStartMovie` | property |  |  |  | 0xfbf |
| `StartMPARAutomations` | property |  |  |  | 0x1078 |

### SEQUENCE_INSTANCE (0x1197, registrar `0x140721710`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `BuildArrivalPoseWithAliasDatabaseGeneric` | method |  |  | `0x140722FF0` | 0x119d;0xfda;0x1198;0xd |
| `BuildStartAddressWithAliasDatabaseGeneric` | method |  |  | `0x140722CA0` | 0xfe8;0xfda;0x1198;0xd |
| `ForceUpdate` | method |  |  | `0x140722840` |  |
| `HideDialogsSubtitles` | method |  |  | `0x140721FF0` |  |
| `MuteDialogs` | method |  |  | `0x140721F80` | 0xb |
| `RetrieveGameObject` | method |  |  | `0x1407229F0` | 0x10;0x3b |
| `SetDialogVolume` | method |  |  | `0x140722670` |  |
| `SetStartingMovie` | method |  |  | `0x140722240` | 0xfbf |
| `SetUseSequenceUpdate` | method |  |  | `0x140722470` | 0xb |

### SOUND_CONFIG_SERVICE (0x1253, registrar `0x1407B6640`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `RegisterCustomSoundCaster` | method |  |  | `0x1407B6FA0` | 0x3fd |
| `RegisterOcclusionRTPC` | method |  |  | `0x1407B6C60` | 0x401 |
| `SetDialogSoundBank` | method |  |  | `0x1407B6DF0` | 0x3fe |
| `SetListenerMaxDistance` | method |  |  | `0x1407B75E0` | 0xd |
| `SetListenerMinDistance` | method |  |  | `0x1407B74D0` | 0xd |
| `SetListenerSmoothTime` | method |  |  | `0x1407B73C0` | 0xd |
| `SetUIMenuSoundComponent` | method |  |  | `0x1407B7100` | 0x3fd |
| `SetUIMusicSoundComponent` | method |  |  | `0x1407B7260` | 0x3fd |
| `SetVolumeRTPC` | method |  |  | `0x1407B6B00` | 0x401 |

### DECAL_MATERIAL (0x08B8, registrar `0x14021C250`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetAlphaFinishValue` | method |  |  | `0x140221F60` |  |
| `SetAlphaPower` | method |  |  | `0x140222140` |  |
| `SetAlphaRadius` | method |  |  | `0x140221BA0` |  |
| `SetAlphaStartValue` | method |  |  | `0x140221D80` |  |
| `SetAlphaThreshold` | method |  |  | `0x1402219C0` |  |
| `SetBaseColorMultiplier` | method |  |  | `0x140221600` |  |
| `SetEmissiveColorMultiplier` | method |  |  | `0x1402217E0` |  |
| `SetTransparencyPriority` | method |  |  | `0x14021FD70` | 0xe |

### ENGINE_TEXTURE_VIDEO (0x0878, registrar `0x14025B2E0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetCurrentFrame` | method |  |  | `0x14025C960` |  |
| `IsPlaying` | method |  |  | `0x14025C960` |  |
| `Pause` | method | 0 | 233 | `0x14025C1A0` |  |
| `Play` | method |  |  | `0x14025BFE0` |  |
| `Resume` | method | 0 | 242 | `0x14025BFE0` |  |
| `SetCurrentFrame` | method |  |  | `0x14025C520` |  |
| `SetLoop` | method |  |  | `0x14025C750` |  |
| `Stop` | method | 0 | 242 | `0x14025C360` |  |

### GAME_OBJECT_GROUP (0x4A38, registrar `0x14044B690`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Activate` | method |  |  | `0x14044C940` |  |
| `Create` | method |  |  | `0x14044C560` |  |
| `CreateFromJson` | method |  |  | `0x14044C290` |  |
| `CreateFromUID` | method |  |  | `0x14044BF20` |  |
| `Deactivate` | method |  |  | `0x14044CAE0` |  |
| `Destroy` | method |  |  | `0x14044C7A0` |  |
| `InitializeFromJson` | method |  |  | `0x14044BD10` |  |
| `InitializeFromUID` | method |  |  | `0x14044BAA0` | 0x10 |

### IK_BEHAVIOR_TEST_CONTROLLER (0x11F1, registrar `0x140A54450`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddIkBehaviorEffector` | method |  |  | `0x140A54FD0` | 0x10 |
| `CreateIkBehavior` | method |  |  | `0x140A54B40` | 0x10;0xe;0xd |
| `CreateTarget` | method |  |  | `0x140A55770` | 0xd;0x11da |
| `DeleteIkBehavior` | method |  |  | `0x140A54D70` | 0x10;0xd |
| `SetEntity` | method |  |  | `0x140A54880` | 0xfda |
| `SetIkBehaviorEffectorParam` | method |  |  | `0x140A55200` | 0x10;0xd |
| `SetIkBehaviorEffectorTarget` | method |  |  | `0x140A554D0` | 0x10;0x11da |
| `Start` | method | 0 | 200 | `0x140A549E0` |  |

### LEAD_TO_CONTROLLER (0x36B6, registrar `0x140C38390`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnArrival` | method |  |  | `0x140131250` |  |
| `OnBackInRange` | method |  |  | `0x140131250` |  |
| `OnFollowerAhead` | method |  |  | `0x140131250` |  |
| `OnFollowerLate` | method |  |  | `0x140131250` | 0xb;0xd |
| `OnMove` | method |  |  | `0x140131250` |  |
| `Pause` | method | 0 | 233 | `0x140C38C30` |  |
| `Resume` | method | 0 | 242 | `0x140C38E10` |  |
| `Start` | method | 0 | 200 | `0x140C38A80` |  |

### PHYSICS_WORLD (0x0860, registrar `0x1401D6B60`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `CopyLayer` | method |  |  | `0x1401D7530` |  |
| `CreateLayer` | method |  |  | `0x1401D73D0` |  |
| `EnableAllCollisionsOfLayer` | method |  |  | `0x1401D7200` |  |
| `EnableCollisionsBetweenLayers` | method |  |  | `0x1401D6F80` | 0x10;0xb |
| `EnableGravity` | method |  |  | `0x1401D7770` |  |
| `ResetCenter` | method |  |  | `0x1401D7C60` |  |
| `SetCenter` | method |  |  | `0x1401D7A60` | 0x3b |
| `SetMaterialContainer` | method |  |  | `0x1401D78B0` | 0x818 |

### SCREEN_SELECTION_CONTROLLER (0x0FE4, registrar `0x140B49590`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `FreezeInputs` | method |  |  | `0x140B4A380` |  |
| `OnFiltered` | method |  |  | `0x140131250` | 0x11da;0xe;0xd |
| `OnNotSelectable` | method |  |  | `0x140131250` | 0x11da |
| `OnReticleUiInstantiated` | method |  |  | `0x140131250` | 0x3b |
| `OnSelectable` | method |  |  | `0x140131250` | 0x11da |
| `Start` | method | 0 | 200 | `0x140B4A030` |  |
| `Stop` | method | 0 | 242 | `0x140B4A1E0` |  |
| `UnfreezeInputs` | method |  |  | `0x140B4A550` |  |

### UA_EVENT_CONTROLLER_MPAR (0x10F5, registrar `0x140956450`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Dispatch` | method |  |  | `0x140956960` |  |
| `OnEndOfSuccess` | method |  |  | `0x140131250` |  |
| `OnEventEndOfInputFail` | method |  |  | `0x140131250` |  |
| `OnEventEndOfInputSuccess` | method |  |  | `0x140131250` |  |
| `OnEventImmediateInputFail` | method |  |  | `0x140131250` |  |
| `OnEventImmediateInputSuccess` | method |  |  | `0x140131250` |  |
| `OnEventOverdrive` | method |  |  | `0x140131250` |  |
| `OnEventStart` | method |  |  | `0x140131250` |  |

### VARIABLE_CONNECTOR (0x002A, registrar `0x1404D76F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Activate` | method |  |  | `0x1404D7BB0` |  |
| `ConnectAlias` | method |  |  | `0x1404D8040` |  |
| `DisconnectAlias` | method |  |  | `0x1404D83B0` | 0x10 |
| `DisconnectAliases` | method |  |  | `0x1404D85B0` |  |
| `GetNoUpdateDuringPause` | method |  |  | `0x1404D8970` | 0xb |
| `SetInstancePoolSize` | method |  |  | `0x1404D8C60` | 0xe |
| `SetNoUpdateDuringPause` | method |  |  | `0x1404D8760` | 0xb |
| `Unactivate` | method |  |  | `0x1404D7D70` |  |

### ALIAS_DATABASE (0x1198, registrar `0x140A2CAB0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x140A2D7A0` |  |
| `FindAlias` | method |  |  | `0x140A2DDD0` | 0x10;0xb |
| `GetAddressAlias` | method |  |  | `0x140A2D950` | 0x10;0xfe8 |
| `GetCharacterAlias` | method |  |  | `0x140A2DB90` | 0x10;0xfa6 |
| `RemoveAlias` | method |  |  | `0x140A2D550` | 0x10 |
| `SetFullBodyAlias` | method |  |  | `0x140A2CFF0` | 0x10;0x1 |
| `SetSingleAlias` | method |  |  | `0x140A2D270` | 0x10;0x1 |

### ANIMATION_PLAYER (0x123B, registrar `0x140A37370`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GenerateFootStepEvents` | method |  |  | `0x140A38EB0` | 0xfa2;0x10 |
| `GetAnimCurrentTime` | method |  |  | `0x140A38160` | 0xfa2 |
| `GetAnimDuration` | method |  |  | `0x140A383B0` | 0xfa2 |
| `GetAnimEvents` | method |  |  | `0x140A38840` | 0xfa2 |
| `GetAnimTimestep` | method |  |  | `0x140A38630` | 0xfa2 |
| `PlayAnim` | method |  |  | `0x140A37F20` | 0xfa2;0xd;0xb |
| `SetEntity` | method |  |  | `0x140A37D40` | 0xfda |
| `StopAnim` | property |  |  |  | 0xfa2 |

### ARRIVAL_ANTICIPATION_CONTROLLER (0x100E, registrar `0x14090FD00`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnApproach` | method |  |  | `0x140131250` | 0xd |
| `OnLastFoot` | method |  |  | `0x140131250` | 0xd;0xb |
| `OnLastStep` | method |  |  | `0x140131250` | 0xd;0xb |
| `OnRootLimit` | method |  |  | `0x140131250` | 0xd;0xb |
| `OnStart` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140910430` |  |
| `Stop` | method | 0 | 242 | `0x1409105F0` |  |

### GAME_CONFIG_SERVICE (0x120D, registrar `0x1407B39E0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ClearPlayerDialogConfig` | method |  |  | `0x1407B4780` | 0xe |
| `ClearPlayerEntity` | method |  |  | `0x1407B42D0` | 0xe |
| `SetCurrentPlayer` | method |  |  | `0x1407B3DF0` | 0xe |
| `SetDialogLayoutConfig` | method |  |  | `0x1407B4460` | 0xfc3 |
| `SetPlayerDialogConfig` | method |  |  | `0x1407B45B0` | 0xe;0xfb6 |
| `SetPlayerEntity` | method |  |  | `0x1407B4080` | 0xe;0xfda |
| `SetPlayerInputClient` | method |  |  | `0x1407B3F10` | 0xe |

### GENERIC_PATH_SEGMENT (0x1129, registrar `0x140930490`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetEltName` | method |  |  | `0x140931780` |  |
| `GetLength` | method |  |  | `0x140932060` | 0xd |
| `GetPosition_ExtremityEnd` | method |  |  | `0x140931340` |  |
| `GetPosition_ExtremityStart` | method |  |  | `0x140930F30` |  |
| `SetEltName` | method |  |  | `0x140931530` | 0x10 |
| `SetPosition_ExtremityEnd` | method |  |  | `0x140931120` |  |
| `SetPosition_ExtremityStart` | method |  |  | `0x140930D10` |  |

### GMK_CONTEXT (0x1145, registrar `0x140A5E500`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `CreateGameplayMapping` | method |  |  | `0x140A5F620` | 0x10;0xd |
| `SetAllowStandPuppeteer` | method |  |  | `0x140A5FC10` | 0xb |
| `SetContextType` | method |  |  | `0x140A5FFD0` | 0x10 |
| `SetGMKSpeed` | method | 1 | 18 | `0x140A5F450` | 0xd |
| `SetGameplayMappingIdleTimes` | method |  |  | `0x140A5F960` | 0xd |
| `SetMovementAnimationSpeedRange` | method |  |  | `0x140A5F130` | 0x10;0xd |
| `SetRotationInertia` | method |  |  | `0x140A5FE00` | 0xd |
| `CreateNamedContext` | property |  |  |  | 0x10;0xd |
| `CreateNewGameplayMapping` | property |  |  |  | 0x10 |
| `SetContextAnimationSpeedRange` | property |  |  |  | 0xd |
| `SetGameplayMappingAngularRange` | property |  |  |  | 0xd |
| `SetGameplayMappingAnimationSpeedRange` | property |  |  |  | 0xd |
| `SetGameplayMappingContextAlias` | property |  |  |  | 0x10 |
| `SetGameplayMappingIddleMovement` | property |  |  |  | 0x10;0xd |
| `SetGameplayMappingPreviousMovement` | property |  |  |  | 0x10 |
| `SetGameplayMappingPrimaryButton` | property |  |  |  | 0xd |
| `SetGameplayMappingProceduralRotationSpeed` | property |  |  |  | 0xd |

### HAND_IN_HAND_CONTROLLER (0x10CE, registrar `0x140A4C520`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `FadeIn` | method |  |  | `0x140A53DF0` |  |
| `FadeOut` | method |  |  | `0x140A53F60` |  |
| `OnLeftHandRelease` | method |  |  | `0x140131250` |  |
| `OnLeftHandTake` | method |  |  | `0x140131250` |  |
| `OnRightHandRelease` | method |  |  | `0x140131250` |  |
| `OnRightHandTake` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140A53C90` |  |

### LOCATION_ALERT_CONTROLLER (0x1056, registrar `0x1407086B0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnBackLeft` | method |  |  | `0x140131250` |  |
| `OnBackRight` | method |  |  | `0x140131250` |  |
| `OnFrontLeft` | method |  |  | `0x140131250` |  |
| `OnFrontRight` | method |  |  | `0x140131250` |  |
| `OnLeft` | method |  |  | `0x140131250` |  |
| `OnRight` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140708F80` |  |

### NAV_MESH (0x36B0, registrar `0x140BFBAE0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetMaxX` | method |  |  | `0x140BFC340` |  |
| `GetMaxY` | method |  |  | `0x140BFC6E0` |  |
| `GetMaxZ` | method |  |  | `0x140BFCA80` |  |
| `GetMinX` | method |  |  | `0x140BFC170` |  |
| `GetMinY` | method |  |  | `0x140BFC510` |  |
| `GetMinZ` | method |  |  | `0x140BFC8B0` |  |
| `LoadNavFile` | method |  |  | `0x140BFBFA0` | 0x10 |

### PHYSICS_TRIGGER (0x0870, registrar `0x1401D5230`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Create` | method |  |  | `0x1401D5B30` | 0x1;0x7e0 |
| `CreateWithDefaultShape` | method |  |  | `0x1401D5DC0` | 0x1 |
| `Enable` | method |  |  | `0x1401D5710` | 0x1;0xb |
| `EnableEvents` | method |  |  | `0x1401D64B0` | 0x1;0xb |
| `Exist` | method |  |  | `0x1401D5940` | 0x1;0xb |
| `SetLayer` | method |  |  | `0x1401D6260` | 0x1;0x10 |
| `SetShape` | method |  |  | `0x1401D5FC0` | 0x1;0x7e0 |

### SCRIPT_FUNCTION (0x113A, registrar `0x1406FED10`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `KillContext` | method |  |  | `0x140700170` | 0x10 |
| `OnCall` | method |  |  | `0x140131250` |  |
| `OnInterrupt` | method |  |  | `0x140131250` | 0x10 |
| `Preload` | method |  |  | `0x1406FFDE0` |  |
| `Start` | method | 0 | 200 | `0x1406FFC00` |  |
| `StopScript` | method | 0 | 102 | `0x140700440` |  |
| `Unload` | method |  |  | `0x1406FFFA0` |  |

### TRAFFIC_PARKING_CONTROLLER (0x1239, registrar `0x140CA4450`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnCompleted` | method |  |  | `0x140131250` |  |
| `OnCompletedEx` | method |  |  | `0x140131250` | 0xfa6;0xd;0xe |
| `OnProcessed` | method |  |  | `0x140131250` |  |
| `OnProcessedEx` | method |  |  | `0x140131250` | 0xfa6;0xd;0xe |
| `OnStart` | method |  |  | `0x140131250` |  |
| `QuitParking` | method |  |  | `0x140CA4F90` |  |
| `Start` | method | 0 | 200 | `0x140CA4DD0` |  |

### UA_EVENT_CONTROLLER_PAR (0x10F6, registrar `0x140956CE0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Dispatch` | method |  |  | `0x1409571A0` |  |
| `OnEventEndOfInputFail` | method |  |  | `0x140131250` |  |
| `OnEventEndOfInputSuccess` | method |  |  | `0x140131250` |  |
| `OnEventInputFail` | method |  |  | `0x140131250` |  |
| `OnEventInputSuccess` | method |  |  | `0x140131250` |  |
| `OnEventNoInteraction` | method |  |  | `0x140131250` |  |
| `OnEventStart` | method |  |  | `0x140131250` |  |

### VARIABLE_CONNECTOR_INSTANCE (0x002F, registrar `0x1404DB0F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Activate` | method |  |  | `0x1404DB540` |  |
| `ConnectAlias` | method |  |  | `0x1404DBAD0` |  |
| `ConnectAliasFromGameObject` | method |  |  | `0x1404DBDE0` | 0x10;0x3b |
| `DisconnectAlias` | method |  |  | `0x1404DC110` | 0x10 |
| `DisconnectAliases` | method |  |  | `0x1404DC310` |  |
| `Instanciate` | method |  |  | `0x1404DC4B0` | 0x2a |
| `Unactivate` | method |  |  | `0x1404DB700` |  |

### ACTION3D_SERVICE (0x0FD0, registrar `0x140876270`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ActivateSingleVisibilityTag` | method |  |  | `0x140876600` | 0x10 |
| `DeactivateSingleVisibilityTag` | method |  |  | `0x140876740` | 0x10 |
| `GetContext` | method |  |  | `0x140876A30` | 0x11da;0x23 |
| `SetCountInteractiveScreenActions` | method |  |  | `0x140876FA0` | 0xb |
| `SetCountVisibleScreenActions` | method |  |  | `0x140876ED0` | 0xb |
| `SetVisibilityTag` | method |  |  | `0x1408768E0` | 0x10 |

### CLOSEUP_LIGHTING_MANAGER (0x088C, registrar `0x14013B580`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddCloseUpLightedObject` | method |  |  | `0x14013C2B0` | 0x7d9 |
| `ClearCloseUpLightedObjects` | method |  |  | `0x14013C6B0` |  |
| `GetSpecularFactor` | method |  |  | `0x14013BC50` | 0xe;0xd |
| `RemoveCloseUpLightedObject` | method |  |  | `0x14013C4B0` | 0x7d9 |
| `SetSpecularFactor` | method |  |  | `0x14013BE70` | 0xe;0xd |
| `UpdateLightManipulatorRelativePosition` | method |  |  | `0x14013C080` | 0xe;0xd |
| `GetDirectionalLight1` | property |  |  |  | 0x802 |
| `GetDirectionalLight2` | property |  |  |  | 0x802 |
| `GetProjectorShadowLight` | property |  |  |  | 0x882 |

### CLOTH_WORLD (0x07DF, registrar `0x1401C35F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AdvanceSimulation` | method |  |  | `0x1401C38D0` | 0xd |
| `IgnoreTimeScale` | method |  |  | `0x1401C3B10` |  |
| `PatchForMovieRecording` | method |  |  | `0x1401C39D0` |  |
| `SetAllUpdateDisabled` | method |  |  | `0x1401C3BB0` |  |
| `SetAllUpdateNormal` | method |  |  | `0x1401C3D50` |  |
| `SetAllUpdateSkinned` | method |  |  | `0x1401C3C80` |  |

### CONTROLLER_SYNC (0x1189, registrar `0x140C3FC60`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnOtherJoin` | method |  |  | `0x140131250` |  |
| `OnStart` | method |  |  | `0x140131250` |  |
| `OnSync` | method |  |  | `0x140131250` |  |
| `OnTimeOut` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140C40440` |  |
| `StopAll` | method |  |  | `0x140C40620` |  |

### MARCH_CONTROLLER (0x36BA, registrar `0x140C39560`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnEnrollDisabled` | method |  |  | `0x140131250` |  |
| `OnEnrollEnabled` | method |  |  | `0x140131250` |  |
| `OnEnrollStarted` | method |  |  | `0x140131250` |  |
| `OnPreempted` | method |  |  | `0x140131250` |  |
| `RequestEnroll` | method |  |  | `0x140C39CE0` |  |
| `Start` | method | 0 | 200 | `0x140C39B20` |  |

### OBSTACLE_CORRECTION (0x11D9, registrar `0x140AA14F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `BlendToAddress` | method |  |  | `0x140AA25F0` | 0xfe8;0xd |
| `BlendToZone` | method |  |  | `0x140AA2360` | 0xfc5;0xd |
| `Clear` | method | 0 | 11 | `0x140AA1FB0` |  |
| `GetTargetAddress` | method |  |  | `0x140AA2880` | 0xfe8 |
| `Init` | method | 0 | 10 | `0x140AA1D50` | 0xfa6 |
| `SetActive` | method | 1 | 5862 | `0x140AA2160` | 0xb |

### POINT_LIGHT (0x0801, registrar `0x14027B0F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetCastNegativeX` | method |  |  | `0x14027D340` |  |
| `SetCastNegativeY` | method |  |  | `0x14027D700` |  |
| `SetCastNegativeZ` | method |  |  | `0x14027DAC0` |  |
| `SetCastPositiveX` | method |  |  | `0x14027D160` | 0xb |
| `SetCastPositiveY` | method |  |  | `0x14027D520` |  |
| `SetCastPositiveZ` | method |  |  | `0x14027D8E0` |  |

### PRIMITIVE_SET (0x082A, registrar `0x140208ED0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x14020A060` |  |
| `PushBox` | method |  |  | `0x1402097F0` |  |
| `PushCircle` | method |  |  | `0x140209A60` |  |
| `PushLine` | method |  |  | `0x1402092F0` | 0x19;0x13 |
| `PushSphere` | method |  |  | `0x140209580` |  |
| `PushText3D` | method |  |  | `0x140209D50` |  |

### PROJECTOR_LIGHT (0x0882, registrar `0x14027EBC0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetProjectionFar` | method |  |  | `0x140282020` |  |
| `SetProjectionHeight` | method |  |  | `0x140281920` |  |
| `SetProjectionNear` | method |  |  | `0x140281E70` |  |
| `SetProjectionPenumbraHeight` | method |  |  | `0x140281CB0` |  |
| `SetProjectionPenumbraWidth` | method |  |  | `0x140281AF0` |  |
| `SetProjectionWidth` | method |  |  | `0x140281750` | 0xd |

### SCENE (0x0FAB, registrar `0x14073E300`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddArea` | method |  |  | `0x14073EEF0` | 0xfa0 |
| `CheckIfValidAndDumpReport` | method |  |  | `0x14073E7F0` |  |
| `Preload` | method |  |  | `0x14073F330` |  |
| `RemoveArea` | method |  |  | `0x14073F110` | 0xfa0 |
| `Unload` | method |  |  | `0x14073F510` |  |
| `WaitLoad` | method |  |  | `0x14073F6F0` |  |

### SCRIPT_EVENT_CONTROLLER (no class id, registrar `0x14058FA80`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Kill` | method | 0 | 1 | `0x140590230` |  |
| `KillChildByContext` | method |  |  | `0x1405903F0` | 0x10 |
| `KillChildren` | method |  |  | `0x140590050` |  |
| `OnKill` | method |  |  | `0x140131250` |  |
| `SetInstanceContext` | method |  |  | `0x1405906A0` | 0x10 |
| `SetRootController` | method |  |  | `0x14058FDE0` | 0x1e |

### STORYBOARD_SCENE (0x1135, registrar `0x140A13440`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetNextElement` | method |  |  | `0x140A15860` | 0x107f |
| `GetSceneList` | method |  |  | `0x140A15480` | 0x23 |
| `GetScriptExpression` | method |  |  | `0x140A15C20` | 0x10 |
| `SetNextElement` | method |  |  | `0x140A15630` | 0x107f |
| `SetSceneList` | method |  |  | `0x140A15230` |  |
| `SetScriptExpression` | method |  |  | `0x140A15A10` | 0x10 |

### THOUGHT_CONFIG (0x0FEB, registrar `0x140B4FF60`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddTask` | method |  |  | `0x140B51260` | 0x1156 |
| `AddUIAnimation` | method |  |  | `0x140B50E60` | 0xfef |
| `Clear` | method | 0 | 11 | `0x140B50800` |  |
| `ClearTasks` | method |  |  | `0x140B510A0` |  |
| `ClearUIAnimations` | method |  |  | `0x140B50CA0` |  |
| `Duplicate` | method |  |  | `0x140B509B0` | 0xfeb |

### TUS_SERVICE (0x1217, registrar `0x14082BDC0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Create` | method |  |  | `0x14082C110` | 0x10;0xe |
| `Destroy` | method |  |  | `0x14082C350` |  |
| `GetErrorString` | method |  |  | `0x14082C460` | 0xe;0x10 |
| `RegisterActiveUser` | method |  |  | `0x14082C610` | 0xe |
| `UnregisterActiveUser` | method |  |  | `0x14082C760` | 0xe |
| `UnregisterActiveUsers` | method |  |  | `0x14082C8A0` |  |

### UI_CONTROLLER (0x1247, registrar `0x140938680`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnEvent` | method |  |  | `0x140131250` | 0x4651;0x10;0x405 |
| `OnInstanciated` | method |  |  | `0x140131250` | 0x4651 |
| `OnReleased` | method |  |  | `0x140131250` |  |
| `PostScriptInit` | method |  |  | `0x140938F40` |  |
| `Start` | method | 0 | 200 | `0x140938BE0` |  |
| `Stop` | method | 0 | 242 | `0x140938DA0` |  |

### VARIABLE_CONTROLLER (no class id, registrar `0x1404DDC00`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnChanged` | method |  |  | `0x140131250` |  |
| `OnInvalid` | method |  |  | `0x140131250` |  |
| `OnStop` | method |  |  | `0x140131250` |  |
| `OnValid` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x1404DE030` |  |
| `Stop` | method | 0 | 242 | `0x1404DE1F0` |  |

### VIBRATE_CONTROLLER (0x11E2, registrar `0x140948420`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFadeInDone` | method |  |  | `0x140131250` |  |
| `OnStarted` | method |  |  | `0x140131250` |  |
| `OnStopped` | method |  |  | `0x140131250` |  |
| `OnTimeOut` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140948EB0` |  |
| `Stop` | method | 0 | 242 | `0x140949090` |  |

### VIDEO_PLAYER_CONTROLLER (0x10AB, registrar `0x14095AC20`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `OnLastFrame` | method |  |  | `0x140131250` |  |
| `Pause` | method | 0 | 233 | `0x14095B410` |  |
| `Play` | method |  |  | `0x14095B250` |  |
| `Preload` | method |  |  | `0x14095B0A0` |  |
| `Resume` | method | 0 | 242 | `0x14095B5C0` |  |

### APPROACH_CONTROLLER (0x36BF, registrar `0x140C25AC0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnBeginMove` | method |  |  | `0x140C26380` |  |
| `OnBeginStand` | method |  |  | `0x140C26540` |  |
| `OnUpdateMove` | method |  |  | `0x140C26700` |  |
| `OnUpdateStand` | method |  |  | `0x140C268C0` |  |
| `Start` | method | 0 | 200 | `0x140C261C0` |  |

### CHARACTER_DIALOG_EVENT_CONTROLLER (0x1203, registrar `0x1407610B0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnDialogStart` | method |  |  | `0x140131250` |  |
| `OnDialogStop` | method |  |  | `0x140131250` |  |
| `OnPlayingStart` | method |  |  | `0x140131250` |  |
| `OnPlayingStop` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x1407615F0` |  |

### COM_INSTANCE_LIST (0x0023, registrar `0x14057B460`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Add` | method |  |  | `0x14057BAE0` |  |
| `Clear` | method | 0 | 11 | `0x14057B750` |  |
| `GetNbrElements` | method |  |  | `0x14057B910` | 0xe |
| `Print` | method |  |  | `0x14057BF60` |  |
| `Remove` | method |  |  | `0x14057BD20` | 0x1 |

### COM_VIDEO_INSTANCE (0x4E22, registrar `0x140BDA930`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Pause` | method | 0 | 233 | `0x140BDACA0` |  |
| `Play` | method |  |  | `0x140BDAAF0` |  |
| `SetFrame` | method |  |  | `0x140BDB000` |  |
| `SetLooped` | method |  |  | `0x140BDB220` |  |
| `Stop` | method | 0 | 242 | `0x140BDAE50` |  |

### FX_EVENTS (0x0891, registrar `0x1402179C0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `InvokeFXEvent` | method |  |  | `0x140217D30` | 0x10;0x19 |
| `InvokeFXEventAtFromQDReference` | method |  |  | `0x140218900` |  |
| `InvokeFXEventFromQDReference` | method |  |  | `0x140218520` |  |
| `InvokeFXEventInterpolateFromQDReference` | method |  |  | `0x140218D80` |  |
| `InvokeFXEventNowFromQDReference` | method |  |  | `0x140218280` |  |

### GAME_OBJECT_GROUP_COLLECTION (0x4A39, registrar `0x14044D390`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Activate` | method |  |  | `0x14044DC90` |  |
| `Create` | method |  |  | `0x14044D860` |  |
| `Deactivate` | method |  |  | `0x14044DF10` |  |
| `Destroy` | method |  |  | `0x14044DAD0` |  |
| `Push` | method |  |  | `0x14044D640` | 0x4a38 |

### GC_ANIMATION_SYSTEM (no class id, registrar `0x14043E440`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `IsFullAnim` | method |  |  | `0x140434640` |  |
| `IsFullMokit` | method |  |  | `0x140434650` |  |
| `LoadAttachments` | method | 3 | 67 | `0x140434670` |  |
| `ResetToBindPose` | method |  |  | `0x140434600` |  |
| `SaveAttachments` | method | 3 | 73 | `0x140434660` |  |

### PHYSICS_ALL (0x085F, registrar `0x1401D12D0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Enable` | method |  |  | `0x1401D16C0` | 0x1;0xb |
| `GetState` | method |  |  | `0x1401D1B50` | 0x1;0x7de |
| `SetGravityFactor` | method |  |  | `0x1401D18E0` | 0x1;0xd |
| `SetState` | method |  |  | `0x1401D1DD0` | 0x1;0x7de |
| `WakeUp` | method |  |  | `0x1401D2050` | 0x1 |

### PREDICT_MOTION_TARGET (0x101A, registrar `0x14075E520`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetCheckDestinationValid` | method |  |  | `0x14075F660` | 0xb |
| `SetCheckDestinationValid` | method |  |  | `0x14075F840` | 0xb |
| `SetDestFromEntity` | method |  |  | `0x14075EC30` | 0xfda |
| `SetDestFromLine` | method |  |  | `0x14075EF60` | 0xfda |
| `SetDestFromSphere` | method |  |  | `0x14075F330` | 0xfda;0xd;0xb |

### ROOMBA_CONTROLLER (0x0FEE, registrar `0x140B39840`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `OnSoundEvent` | method |  |  | `0x140131250` |  |
| `OnStand` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140B3A400` |  |
| `Stop` | method | 0 | 242 | `0x140B3A5B0` |  |

### ROOT_CONTROLLER (0x4A3D, registrar `0x14044A8D0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `CheckActivity` | method |  |  | `0x14044AF80` |  |
| `OnActive` | method |  |  | `0x140131250` |  |
| `OnInactive` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x14044AC30` |  |
| `Stop` | method | 0 | 242 | `0x14044ADE0` |  |

### SCENE_GRAPH (0x07D5, registrar `0x1402478D0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddEntity` | method |  |  | `0x140247AF0` | 0x7d6 |
| `GetCamera` | method |  |  | `0x140248190` | 0xe |
| `GetNbCameras` | method |  |  | `0x140247FC0` |  |
| `RemoveEntity` | method |  |  | `0x140247D70` | 0x7d6 |
| `SortCamerasForUnitTest` | method |  |  | `0x140248430` |  |

### SCRIPT_ENTITY_CONTROLLER_PLAY_ANIM (0x0FC6, registrar `0x140771D20`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `OnInterrupted` | method |  |  | `0x140131250` |  |
| `OnLooped` | method |  |  | `0x140131250` |  |
| `Play` | method |  |  | `0x140772660` |  |
| `SetEnableCollision` | method |  |  | `0x140772820` |  |

### SCRIPT_SOUND_CONTROLLER_POST_EVENT (0x122E, registrar `0x1409F86E0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinished` | method |  |  | `0x140131250` |  |
| `OnPosted` | method |  |  | `0x140131250` |  |
| `Post` | method |  |  | `0x1409F8C50` |  |
| `SmartStop` | method |  |  | `0x1409F8FB0` |  |
| `Stop` | method | 0 | 242 | `0x1409F8E00` |  |

### VARIABLE_CONNECTOR_BANK_INSTANCE (no class id, registrar `0x1404D66E0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Activate` | method |  |  | `0x1404D6A40` |  |
| `ConnectAlias` | method |  |  | `0x1404D6E20` |  |
| `DisconnectAlias` | method |  |  | `0x1404D7070` | 0x10 |
| `DisconnectAliases` | method |  |  | `0x1404D7280` |  |
| `Unactivate` | method |  |  | `0x1404D6C80` |  |

### WALLCLIMB_GOTO_CONTROLLER (0x1006, registrar `0x1409269E0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnArrival` | method |  |  | `0x140131250` |  |
| `Pause` | method | 0 | 233 | `0x140927150` |  |
| `Resume` | method | 0 | 242 | `0x1409272F0` |  |
| `Start` | method | 0 | 200 | `0x140926E00` |  |
| `Stop` | method | 0 | 242 | `0x140926FB0` |  |

### ANIM (0x0FA2, registrar `0x140A31DB0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `BuildArrivalPose` | method |  |  | `0x140A36640` | 0x119d |
| `BuildRelativeToAddress` | method |  |  | `0x140A361C0` | 0xfe8 |
| `BuildRelativeToEntity` | method |  |  | `0x140A36400` | 0xfe8;0xfda |
| `BuildStartAddress` | method |  |  | `0x140A36810` | 0xfe8 |

### ANIMATION_ENGINE (0x3A9A, registrar `0x1403ECF10`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `EnableOptiLodHierarchy` | method |  |  | `0x1403ED2F0` | 0xb |
| `EnableOptiLodMograph` | method |  |  | `0x1403ED3C0` | 0xb |
| `GetDefaultImpulseConfig` | method |  |  | `0x1403ED1F0` | 0x3a99 |
| `ResetToDefault` | method |  |  | `0x1403ED490` |  |

### ANIM_TARGET_CORRECTION_CONTROLLER (0x1012, registrar `0x140A71360`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `OnStart` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140A71970` |  |
| `Stop` | method | 0 | 242 | `0x140A71B30` |  |

### ARRIVAL_ANTICIPATION_CONFIG (0x100D, registrar `0x14090CBF0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddEntitySlot` | method |  |  | `0x14090CFD0` | 0xfda;0xd |
| `AddPredictMotionTargetContainerSlots` | method |  |  | `0x14090D570` | 0x101b;0xd |
| `AddPredictMotionTargetSlot` | method |  |  | `0x14090D2A0` | 0x101a;0xd |
| `ClearSlots` | method |  |  | `0x14090D8C0` |  |

### BLEND_CONTROLLER (0x0FAE, registrar `0x140707320`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `OnTick` | method |  |  | `0x140131250` | 0xd |
| `Start` | method | 0 | 200 | `0x1407077B0` |  |
| `Stop` | method | 0 | 242 | `0x140707960` |  |

### CAMERA_POI_CONTAINER (0x0FCD, registrar `0x1409EB550`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddPOI` | method |  |  | `0x1409EB8C0` | 0xfca |
| `Clear` | method | 0 | 11 | `0x1409EBD00` |  |
| `RemovePOI` | method |  |  | `0x1409EBAE0` | 0xfca |
| `SetActive` | method | 1 | 5862 | `0x1409EBEC0` | 0xb |

### COM_INSTANCE_LIST_ITERATOR (no class id, registrar `0x14057D200`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnItem` | method |  |  | `0x140131250` | 0x1 |
| `OnNoItemFound` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x14057D5A0` |  |
| `Stop` | method | 0 | 242 | `0x14057D750` |  |

### ESCALATOR_ZONE_CONTROLLER (0x11EB, registrar `0x14076B600`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnEnter` | method |  |  | `0x140131250` | 0xfda |
| `OnExit` | method |  |  | `0x140131250` | 0xfda |
| `Start` | method | 0 | 200 | `0x14076DA90` |  |
| `Stop` | method | 0 | 242 | `0x14076DC50` |  |

### FADE_CONTROLLER (0x115B, registrar `0x140935FD0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `FadeIn` | method |  |  | `0x140936540` |  |
| `FadeOut` | method |  |  | `0x140936740` |  |
| `OnFadeEnd` | method |  |  | `0x140131250` |  |
| `OnFadeInterrupted` | method |  |  | `0x140131250` |  |

### FOOTSTEP_SURFACE_CONTROLLER (0x11A2, registrar `0x140A44D70`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFootstep` | method |  |  | `0x140131250` | 0xfda;0xe;0x85e |
| `SetContext` | method |  |  | `0x140A457B0` | 0xe;0x402 |
| `SetFx` | method |  |  | `0x140A45490` | 0xb;0xd;0x3;0xe |
| `Start` | method | 0 | 200 | `0x140A452D0` |  |

### GAME_FACTORY_REQUEST_CONTROLLER_ABC (0x4A3A, registrar `0x14044E3B0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnDone` | method |  |  | `0x140131250` |  |
| `OnNewProgressRatio` | method |  |  | `0x140131250` | 0xd |
| `Start` | method | 0 | 200 | `0x14044E670` |  |
| `Stop` | method | 0 | 242 | `0x14044E820` |  |

### HIDE_AND_SEEK_CONTROLLER (0x1001, registrar `0x140A99980`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnInstanciated` | method |  |  | `0x140131250` | 0x1002 |
| `OnPostInstanciated` | method |  |  | `0x140A9A0D0` |  |
| `Start` | method | 0 | 200 | `0x140A99D80` |  |
| `Stop` | method | 0 | 242 | `0x140A99F30` |  |

### INPUT_CONTROLLER (0x1216, registrar `0x140946A50`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnNewState` | method |  |  | `0x140131250` | 0xd |
| `OnPressed` | method |  |  | `0x140131250` |  |
| `OnReleased` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140946F10` |  |

### MAGNETIC_PATH (0x1029, registrar `0x1407F2B70`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ActivateSegment` | method |  |  | `0x1407F33B0` | 0x10 |
| `SetSegmentContext` | method |  |  | `0x1407F3020` | 0x10;0xd |
| `SetStopAtEnd` | method |  |  | `0x1407F37D0` | 0x10;0xb |
| `UnactivateSegment` | method |  |  | `0x1407F35C0` | 0x10 |

### MAGNETIC_SEGMENT (0x112A, registrar `0x1407F8490`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnEntry` | method |  |  | `0x140131250` |  |
| `OnExit` | method |  |  | `0x140131250` |  |
| `OnOppositeWay` | method |  |  | `0x140131250` |  |
| `OnRightWay` | method |  |  | `0x140131250` |  |

### PIGEON_MANAGER (0x36BB, registrar `0x140C23F50`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddInteractor` | method |  |  | `0x140C243F0` | 0xfda;0xd |
| `AddSpot` | method |  |  | `0x140C243F0` | 0xfe8;0xd;0xe |
| `Clear` | method | 0 | 11 | `0x140C243F0` |  |
| `Start` | method | 0 | 200 | `0x140C243F0` |  |

### PLAYER_INPUT_CONTROLLER (0x1241, registrar `0x140947640`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnNewState` | method |  |  | `0x140131250` | 0xd |
| `OnPressed` | method |  |  | `0x140131250` |  |
| `OnReleased` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140947B50` |  |

### PREDICT_MOTION_TARGET_CONTAINER (0x101B, registrar `0x14075FB10`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddTarget` | method |  |  | `0x14075FE00` | 0x101a |
| `Clear` | method | 0 | 11 | `0x140760240` |  |
| `RemoveTarget` | method |  |  | `0x140760020` | 0x101a |
| `SetActive` | method | 1 | 5862 | `0x140760400` | 0xb |

### SCRIPT_DELAY (0x10AC, registrar `0x140704300`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `Pause` | method | 0 | 233 | `0x1407048A0` |  |
| `Resume` | method | 0 | 242 | `0x140704A50` |  |
| `Start` | method | 0 | 200 | `0x1407046E0` |  |

### SCRIPT_ENTITY_CONTROLLER_DISTANCE (0x1147, registrar `0x14076FB60`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnChange` | method |  |  | `0x140131250` | 0xd |
| `OnEnter` | method |  |  | `0x140131250` |  |
| `OnExit` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140770100` |  |

### SCRIPT_ENTITY_ONSCREEN_CONTROLLER (0x1014, registrar `0x140783610`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnEnterScreenZone` | method |  |  | `0x140131250` |  |
| `OnExitScreenZone` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140783C60` |  |
| `Stop` | method | 0 | 242 | `0x140783E10` |  |

### SCRIPT_FUNCTION_CALL (0x113B, registrar `0x1407019C0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ActivityChecker_Internal` | method |  |  | `0x140701E40` |  |
| `Interrupt` | method |  |  | `0x1407026A0` |  |
| `OnFinish` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x1407020C0` |  |

### SEQUENCE_MOVIE_TIME_CONTROLLER (0x0FDC, registrar `0x1407141C0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnRatio` | method |  |  | `0x140131250` | 0xd |
| `OnStart` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140714840` |  |
| `Stop` | method | 0 | 242 | `0x140714A00` |  |

### STAIRS_ZONE_CONTROLLER (0x11EA, registrar `0x140785600`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnEnter` | method |  |  | `0x140131250` | 0xfda |
| `OnExit` | method |  |  | `0x140131250` | 0xfda |
| `Start` | method | 0 | 200 | `0x140787A10` |  |
| `Stop` | method | 0 | 242 | `0x140787BD0` |  |

### TRAFFIC_SIGNALS_CONTROLLER (0x1235, registrar `0x140CA5B00`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnPedestrianSignalNewState` | method |  |  | `0x140131250` | 0xe |
| `OnStart` | method |  |  | `0x140131250` |  |
| `OnTrafficSignalNewState` | method |  |  | `0x140131250` | 0xe |
| `Start` | method | 0 | 200 | `0x140CA5F20` |  |

### TUS_LOAD_USER_DATA_FROM_SERVER_CONTROLLER (0x1283, registrar `0x140831830`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnDone` | method |  |  | `0x140131250` |  |
| `OnEmpty` | method |  |  | `0x140131250` |  |
| `OnError` | method |  |  | `0x140131250` | 0xe |
| `Start` | method | 0 | 200 | `0x140831C60` |  |

### TUS_LOAD_VUSER_DATA_FROM_SERVER_CONTROLLER (0x1219, registrar `0x140832D30`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnDone` | method |  |  | `0x140131250` |  |
| `OnEmpty` | method |  |  | `0x140131250` |  |
| `OnError` | method |  |  | `0x140131250` | 0xe |
| `Start` | method | 0 | 200 | `0x140833190` |  |

### VARIABLE_CONTAINER (0x0032, registrar `0x1404DC6E0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `RegisterBool` | method |  |  | `0x1404DCAB0` | 0x10;0xb |
| `RegisterFloat` | method |  |  | `0x1404DCF80` |  |
| `RegisterInt` | method |  |  | `0x1404DCD20` |  |
| `Unregister` | method |  |  | `0x1404DD1E0` |  |

### VIDEO_CONTROLLER (0x10A2, registrar `0x14095BDD0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinished` | method |  |  | `0x140131250` | 0x4e22 |
| `OnInstantiated` | method |  |  | `0x140131250` | 0x4e22 |
| `Start` | method | 0 | 200 | `0x14095C240` |  |
| `Stop` | method | 0 | 242 | `0x14095C400` |  |

### WAIT_IN_LINE_CONFIG (0x36B2, registrar `0x140C42AB0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `LockLine` | method |  |  | `0x140C42E90` |  |
| `TeleportAddress` | method |  |  | `0x140C43430` | 0xfe8;0xe |
| `TeleportToSlot` | method |  |  | `0x140C431D0` | 0xfda;0xe |
| `UnlockLine` | method |  |  | `0x140C43030` |  |

### ACHIEVEMENT_UNLOCK_CONTROLLER (0x1222, registrar `0x140828EC0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnDone` | method |  |  | `0x140131250` |  |
| `OnError` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140829230` |  |

### ACTION3D_BEHAVIOR_GOTO_CONFIG_CI (0x125A, registrar `0x14087D740`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ClearTargetSequences` | method |  |  | `0x14087DE40` |  |
| `Duplicate` | method |  |  | `0x14087DC20` | 0x125a |
| `RegisterGoToTargetSequence` | method |  |  | `0x14087DFF0` | 0x10c0;0x10;0x1198;0xd |

### ACTION3D_UI_LINKS_CONTROLLER (0x0FE1, registrar `0x14091E0B0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnUiInstantiated` | method |  |  | `0x140131250` | 0x3b |
| `Start` | method | 0 | 200 | `0x14091E700` |  |
| `Stop` | method | 0 | 242 | `0x14091E8B0` |  |

### AMBIENCE_CONTROL_DB (0x0881, registrar `0x1401DC080`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ActivateBin` | method |  |  | `0x1401DB980` | 0x10 |
| `ActivateBinEnd` | method |  |  | `0x1401DBB80` | 0x10 |
| `DeactivateBin` | method |  |  | `0x1401DBD80` | 0x10 |

### BILLBOARD (0x0874, registrar `0x1401DD270`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetFlags` | method |  |  | `0x1401DE420` | 0xe;0xb |
| `SetTexture` | method |  |  | `0x1401DE1D0` | 0x859 |
| `SetTextureNull` | method |  |  | `0x1401DE660` |  |

### CAMERA_BEHAVIOR_FREE (0x1087, registrar `0x1409A98D0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ActivateInputs` | method |  |  | `0x1409AE8F0` |  |
| `CopyFromEngineCamera` | method |  |  | `0x1409AEC10` | 0x7d7 |
| `UnactivateInputs` | method |  |  | `0x1409AEA80` |  |

### CAMERA_CHARACTER_COLLIDER_CONTROLLER (0x0FDB, registrar `0x140B281E0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnEnter` | method |  |  | `0x140131250` | 0xfda |
| `OnExit` | method |  |  | `0x140131250` | 0xfda |
| `Start` | method | 0 | 200 | `0x140B284D0` |  |

### CATALOG_GROUP (0x1268, registrar `0x1407F0D20`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddCatalog` | method |  |  | `0x1407F0FC0` | 0x3;0xb |
| `Load` | method |  |  | `0x1407F11D0` |  |
| `Unload` | method |  |  | `0x1407F1380` |  |

### CHEAT_CODE_CONTROLLER (0x1000, registrar `0x140916260`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnCheat` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140916580` |  |
| `Stop` | method | 0 | 242 | `0x140916730` |  |

### DECAL_PROJECTOR (0x08AB, registrar `0x1401E8770`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetEnable` | method |  |  | `0x1401E8F10` |  |
| `SetBlendFactor` | method |  |  | `0x1401E90C0` |  |
| `SetEnable` | method |  |  | `0x1401E8D30` | 0xb |

### DIRECTIONAL_LIGHT (0x0802, registrar `0x140268300`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetNbSplitShadow` | method |  |  | `0x140269120` |  |
| `SetShadowAttenuationFar` | method |  |  | `0x140269310` |  |
| `SetSplitParams` | method |  |  | `0x1402694F0` |  |

### DRONE_BEHAVIOR_CONTROLLER (0x0FA4, registrar `0x140A72740`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnSoundEvent` | method |  |  | `0x140131250` | 0xfda;0x10 |
| `Start` | method | 0 | 200 | `0x140A72C00` |  |
| `Stop` | method | 0 | 242 | `0x140A72DB0` |  |

### FOG_DENSITY_VOLUME (0x08B7, registrar `0x140263110`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetAbsorption` | method |  |  | `0x140263FA0` | 0xd |
| `SetEnable` | method |  |  | `0x140263BB0` | 0xb |
| `SetScatteringFactor` | method |  |  | `0x140263DC0` | 0xd |

### GAME_CONTROLLER (0x0FCE, registrar `0x1407BAB10`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddLoadingZoneId` | method |  |  | `0x1407BACE0` | 0xe |
| `CreateLoadingZoneId` | method |  |  | `0x1407BAF70` |  |
| `SetLoadingZoneId` | method |  |  | `0x1407BB110` | 0xe |

### GATHERING_CONFIG (0x36B4, registrar `0x140C34090`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetComfortSpan` | method |  |  | `0x140C34610` |  |
| `Initialize` | method |  |  | `0x140C347D0` |  |
| `SetComfortSpan` | method |  |  | `0x140C34450` | 0xd |

### GPS (0x123E, registrar `0x140A7FFB0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `IsEnable` | method |  |  | `0x140A804B0` |  |
| `SetEnable` | method |  |  | `0x140A802D0` |  |
| `SetOption` | method |  |  | `0x140A80670` |  |

### GRAPHIC_OPTIONS_CONTROLLER (0x1186, registrar `0x14085F830`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnChange` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x14085F4E0` |  |
| `Stop` | method | 0 | 242 | `0x14085F690` |  |

### IHM_ELEMENT_3D (0x086A, registrar `0x140186E90`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetDimensions` | method |  |  | `0x140187030` | 0xd |
| `SetNode` | method |  |  | `0x140187430` | 0x1 |
| `SetOffset` | method |  |  | `0x140187240` | 0x19 |

### IHM_ELEMENT_POLY_ABC (0x082F, registrar `0x140188080`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Fade` | method |  |  | `0x140188860` | 0xd;0xb |
| `SetFadeMinimumAlphaValue` | method |  |  | `0x140188A80` | 0xe |
| `SetMaterial` | method |  |  | `0x1401881F0` | 0x854 |

### IHM_ELEMENT_QUAD (0x07FC, registrar `0x140188E20`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetColors` | method |  |  | `0x140189390` | 0x13 |
| `SetMappingCoordinates` | method |  |  | `0x1401895F0` | 0x15 |
| `SetPoints` | method |  |  | `0x1401890A0` | 0x15 |

### IK_CONSTRAINT_CONTROLLER (0x1206, registrar `0x140A571F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddEffector` | method |  |  | `0x140A575E0` | 0x1209 |
| `Start` | method | 0 | 200 | `0x140A576A0` |  |
| `StopImmediate` | method |  |  | `0x140A57800` |  |

### IMAGE_BASED_LIGHT (0x08A3, registrar `0x14026E9E0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Enable` | method |  |  | `0x14026F200` | 0xb |
| `SetIntensity` | method |  |  | `0x14026F400` |  |
| `SetSpecularSets` | method |  |  | `0x14026F5E0` |  |

### INPUT_CLIENT_LOG_CONTROLLER (0x1212, registrar `0x1409449F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnLogin` | method |  |  | `0x140131250` | 0xe |
| `OnLogout` | method |  |  | `0x140131250` | 0xe |
| `Start` | method | 0 | 200 | `0x140944DB0` |  |

### INPUT_DEVICE_CONNECTION_CONTROLLER (0x1180, registrar `0x140945DC0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnConnect` | method |  |  | `0x140131250` | 0xe |
| `OnDisconnect` | method |  |  | `0x140131250` | 0xe |
| `Start` | method | 0 | 200 | `0x140946260` |  |

### LIGHT_PROBE_VOLUME (0x08AA, registrar `0x140266040`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Enable` | method |  |  | `0x140266450` | 0xb |
| `SetColor` | method |  |  | `0x140266830` |  |
| `SetIntensity` | method |  |  | `0x140266650` |  |

### LIVE_STREAMING_CONTROLLER (0x1213, registrar `0x14082A870`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnNewSocialCommand` | method |  |  | `0x140131250` | 0x10;0xe |
| `OnNewSocialMessage` | method |  |  | `0x140131250` | 0x10 |
| `Start` | method | 0 | 200 | `0x14082AC10` |  |

### MENU_CONTROLLER_RUN (0x10B1, registrar `0x1409373B0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `OnNewItemSelected` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140937790` |  |

### MIND_PALACE_SERVICE (0x0FC7, registrar `0x140A9B120`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x140A9B730` |  |
| `SetThoughtLayoutSetConfig` | method |  |  | `0x140A9B3B0` | 0xfc9 |
| `SetThoughtList` | method |  |  | `0x140A9B5B0` | 0x123c |

### NETWORK_USER_CONNECTION_CONTROLLER (0x1226, registrar `0x14082B770`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnSignedIn` | method |  |  | `0x140131250` |  |
| `OnSignedOut` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x14082BB30` |  |

### PAINTING_CONTROLLER (0x1224, registrar `0x140B34130`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnAllLayersCompleted` | method |  |  | `0x140131250` |  |
| `OnLayerCompleted` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140B343F0` |  |

### PIGEON_EVENT_CONTROLLER (0x36BC, registrar `0x140C23850`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFly` | method |  |  | `0x140131250` | 0x10 |
| `OnHide` | method |  |  | `0x140131250` | 0x10 |
| `Start` | method | 0 | 200 | `0x140C23C10` |  |

### PLAYER_DEVICE_ABC (0x123F, registrar `0x1409499F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `DisabledDuringPause` | method |  |  | `0x140949F60` | 0xb |
| `SetActive` | method | 1 | 5862 | `0x140949BA0` | 0xb |
| `SetPlayerIndex` | method |  |  | `0x140949D90` | 0xe |

### RESOURCE_CONTROLLER (0x1138, registrar `0x14073C920`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFailed` | method |  |  | `0x140131250` |  |
| `OnSuccess` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x14073CC80` |  |

### SCRIPT_SOUND_CONTROLLER_GET_RTPC (0x122D, registrar `0x1409F7180`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnValueChanged` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x1409F7680` |  |
| `Stop` | method | 0 | 242 | `0x1409F7830` |  |

### SIMPLE_DEBUG_MENU (0x103C, registrar `0x14083F980`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnSelected` | method |  |  | `0x140131250` | 0x3b |
| `Start` | method | 0 | 200 | `0x14083FD50` |  |
| `Stop` | method | 0 | 242 | `0x14083FF00` |  |

### STORYBOARD_SCENE_ELEMENT (0x1136, registrar `0x140A17360`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetScriptEntityContainer` | method |  |  | `0x140A17910` | 0xff9 |
| `SetScriptEntityContainer` | method |  |  | `0x140A176D0` | 0xff9 |
| `SetScriptEntityContainerTypeID` | method |  |  | `0x140A17D00` | 0xe |

### STREAMING_CAMERA (0x1244, registrar `0x1408DB8F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Register` | method |  |  | `0x1408DBD00` |  |
| `SetFov` | method |  |  | `0x1408DC090` | 0xd |
| `Unregister` | method |  |  | `0x1408DBEB0` |  |

### THOUGHT_LAYOUT_SET_CONFIG (0x0FC9, registrar `0x140B6B4B0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddLayoutConfig` | method |  |  | `0x140B6BBE0` | 0xfc4 |
| `ReplaceLayoutConfig` | method |  |  | `0x140B6B9B0` | 0xfc4 |
| `Reset` | method |  |  | `0x140B6B800` |  |

### TIMED_ENTITY_VALUE_CONTROLLER (0x1238, registrar `0x14088E510`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinished` | method |  |  | `0x140131250` |  |
| `OnStart` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x14088ECE0` |  |

### TUS_FRIEND_STATISTICS_CONTROLLER (0x1039, registrar `0x140830E10`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnDone` | method |  |  | `0x140131250` |  |
| `OnError` | method |  |  | `0x140131250` | 0xe |
| `Start` | method | 0 | 200 | `0x1408311F0` |  |

### TUS_LOAD_USER_VARIABLES_FROM_SERVER_CONTROLLER (0x1285, registrar `0x1408322F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnDone` | method |  |  | `0x140131250` |  |
| `OnError` | method |  |  | `0x140131250` | 0xe |
| `Start` | method | 0 | 200 | `0x1408326A0` |  |

### TUS_LOAD_VUSER_VARIABLES_FROM_SERVER_CONTROLLER (0x121B, registrar `0x1408338C0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnDone` | method |  |  | `0x140131250` |  |
| `OnError` | method |  |  | `0x140131250` | 0xe |
| `Start` | method | 0 | 200 | `0x140833C50` |  |

### TUS_SAVE_USER_DATA_TO_SERVER_CONTROLLER (0x1284, registrar `0x1408341B0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnDone` | method |  |  | `0x140131250` |  |
| `OnError` | method |  |  | `0x140131250` | 0xe |
| `Start` | method | 0 | 200 | `0x140834580` |  |

### TUS_SAVE_USER_VARIABLES_TO_SERVER_CONTROLLER (0x1286, registrar `0x140834A90`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnDone` | method |  |  | `0x140131250` |  |
| `OnError` | method |  |  | `0x140131250` | 0xe |
| `Start` | method | 0 | 200 | `0x140834E40` |  |

### TUS_SAVE_VUSER_DATA_TO_SERVER_CONTROLLER (0x121A, registrar `0x1408353D0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnDone` | method |  |  | `0x140131250` |  |
| `OnError` | method |  |  | `0x140131250` | 0xe |
| `Start` | method | 0 | 200 | `0x1408357E0` |  |

### TUS_SAVE_VUSER_VARIABLES_TO_SERVER_CONTROLLER (0x121C, registrar `0x140835D20`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnDone` | method |  |  | `0x140131250` |  |
| `OnError` | method |  |  | `0x140131250` | 0xe |
| `Start` | method | 0 | 200 | `0x140836100` |  |

### UI_EVENT_CONTROLLER (0x1230, registrar `0x1409393C0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnEvent` | method |  |  | `0x140131250` | 0x4651;0x10;0x405 |
| `Start` | method | 0 | 200 | `0x140939750` |  |
| `Stop` | method | 0 | 242 | `0x140939910` |  |

### UI_MENU_RESOURCE (0x4652, registrar `0x140BBDE60`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ClearPool` | method |  |  | `0x140BBE560` |  |
| `PrepareInstance` | method |  |  | `0x140BBE1B0` | 0xe |
| `SetPoolSize` | method |  |  | `0x140BBE390` | 0xe |

### WAIT_STREAMING_CONTROLLER (0x127E, registrar `0x1407F1730`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnDone` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x1407F1AA0` |  |
| `Stop` | method | 0 | 242 | `0x1407F1C50` |  |

### WALLCLIMB_CRADLE_CONTROLLER (0x1008, registrar `0x140921AD0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnMove` | method |  |  | `0x140131250` | 0xd |
| `Start` | method | 0 | 200 | `0x1409223E0` |  |
| `Stop` | method | 0 | 242 | `0x140922590` |  |

### WARMING_CONTROLLER (0x1188, registrar `0x14085FBA0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `OnProcessing` | method |  |  | `0x140131250` | 0xd |
| `Start` | method | 0 | 200 | `0x14085FEC0` |  |

### WATCH_ENTITY_CONTROLLER (0x11F3, registrar `0x140A59DF0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetDisplayTarget` | method |  |  | `0x140A5ADA0` | 0xb |
| `Start` | method | 0 | 200 | `0x140A5AAE0` |  |
| `StopImmediate` | method |  |  | `0x140A5AC40` |  |

### WHEELCHAIR_CONTROLLER (0x1095, registrar `0x14092DD90`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnSoundEvent` | method |  |  | `0x140131250` |  |
| `OnStart` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x14092E190` |  |

### ACTION3D_ACTIVATION_CONFIG (0x122B, registrar `0x140875820`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x140875EA0` |  |
| `Duplicate` | method |  |  | `0x140876050` | 0x122b |

### ACTION3D_CONFIG (0x122A, registrar `0x140877730`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x140878550` |  |
| `Duplicate` | method |  |  | `0x1408786F0` | 0x122a |

### ANIM_SOUND_CONTROLLER (0x1119, registrar `0x140A2EFE0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnAnimSound` | method |  |  | `0x140131250` | 0xfda |
| `Start` | method | 0 | 200 | `0x140A2FA10` |  |

### BREAK_OUT_CONFIG (0x0FCF, registrar `0x140B68D70`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Duplicate` | method |  |  | `0x140B695E0` | 0xfcf |
| `Reset` | method |  |  | `0x140B69430` |  |

### CAMERA_BEHAVIOR_SEQUENCE (0x11C3, registrar `0x1409B80B0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetSequence` | method |  |  | `0x1409B8650` | 0x10c0 |
| `SetSequence` | method |  |  | `0x1409B8420` | 0x10c0 |

### CAMERA_BEHAVIOR_WALLCLIMB (0x102D, registrar `0x1409BE4E0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetTargetName` | method |  |  | `0x1409BF2C0` |  |
| `SetTargetName` | method |  |  | `0x1409BF080` | 0x10 |

### CAMERA_ZONE_ENTER_MESSAGE_CONTROLLER (0x113D, registrar `0x1408C3F20`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnMessage` | method |  |  | `0x140131250` | 0xfa6;0xe |
| `Start` | method | 0 | 200 | `0x1408C43B0` |  |

### CAR_GAMEPLAY_INPUT (0x11FB, registrar `0x140915940`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddEngineLoopSound` | method |  |  | `0x140915B80` | 0xe;0x10;0xb;0xd |
| `SetEngineGroupId` | method |  |  | `0x140915F10` | 0xe |

### CONTROLLER_FOLLOW_HAND_IN_HAND_PLAYER (0x0FE7, registrar `0x140768A60`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `FadeIn` | method |  |  | `0x140769150` |  |
| `Start` | method | 0 | 200 | `0x140768FF0` |  |

### DIALOG_CONFIG (0x0FB6, registrar `0x1407AC490`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x1407AD710` |  |
| `ClearAttachmentOverride` | method |  |  | `0x1407AD8C0` |  |

### DRONE_CONFIG_ABC (0x0FA8, registrar `0x140A730B0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `RegisterPointOfInterest` | method |  |  | `0x140A735F0` | 0x11da |
| `SetNavMesh` | method |  |  | `0x140A733B0` | 0x36b0 |

### DRONE_GOTO_PATH_CONTROLLER (0x0FD9, registrar `0x140A74620`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnArrival` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x140A74760` |  |

### DYNAMIC_POSITION_CONTROLLER (0x0FC0, registrar `0x14076AB70`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Start` | method | 0 | 200 | `0x14076AFC0` |  |
| `Stop` | method | 0 | 242 | `0x14076B170` |  |

### GENERIC_ANIM_PARAMETERS (0x1158, registrar `0x140AADA90`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetBoneHeadModifier` | method |  |  | `0x140AAEE80` |  |
| `SetBoneHeadModifier` | method |  |  | `0x140AAED00` |  |

### IHM_ELEMENTS_LIST (0x0807, registrar `0x140185640`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddElement` | method |  |  | `0x140185450` | 0x830 |
| `GetNbrElements` | method |  |  | `0x140185750` | 0xe |

### IHM_ELEMENT_TEXT (0x080A, registrar `0x14018D210`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetFont` | method |  |  | `0x14018D5B0` | 0x82e |
| `SetText` | method |  |  | `0x14018D360` | 0x10 |

### IHM_INTERFACE (0x0805, registrar `0x14018E3A0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Activate` | method |  |  | `0x14018E6B0` |  |
| `AddPage` | method |  |  | `0x14018E490` | 0x806 |

### IHM_PAGE (0x0806, registrar `0x14018EDF0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddElementsList` | method |  |  | `0x14018EEE0` | 0x807 |
| `Show` | method | 0 | 3556 | `0x14018F100` |  |

### LENSE_FLARE (0x0893, registrar `0x140264470`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetGlobalColor` | method |  |  | `0x140264760` | 0xd |
| `SetVisibility` | method |  |  | `0x1402649D0` | 0xb |

### LOADING_CONTROLLER (0x1208, registrar `0x1407EE570`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x1407EECB0` |  |

### LOADING_CONTROLLER_CATALOG (0x1254, registrar `0x1407EF0A0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x1407EF6C0` |  |

### LOADING_CONTROLLER_CATALOG_GROUP (0x1269, registrar `0x1407EFA80`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x1407F00A0` |  |

### LOADING_CONTROLLER_FUNCTION (0x120E, registrar `0x1407F0350`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x1407F0770` |  |

### LOCATION_ALERT_CONFIG (0x1055, registrar `0x140707C80`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `NotifyAddressAlert` | method |  |  | `0x140708180` | 0xfe8 |
| `NotifyLocationAlert` | method |  |  | `0x140707FB0` | 0xfda |

### MAGNETIC_PATH_CONTAINER (0x11F0, registrar `0x1407F5340`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddMagneticPath` | method |  |  | `0x1407F55F0` | 0x1029 |
| `RemoveMagneticPath` | method |  |  | `0x1407F58C0` | 0x1029 |

### MESSAGE_CONTROLLER (0x10CD, registrar `0x1407FBF30`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnMessage` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x1407FC640` |  |

### MESSAGE_LAUNCHER (0x10CC, registrar `0x1407FCA40`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Dispatch` | method |  |  | `0x1407FCCF0` | 0x1078;0x10 |
| `DispatchWithSender` | method |  |  | `0x1407FCF50` | 0x1078;0x10;0x1 |

### NETWORK_CONTROLLER (0x1227, registrar `0x14082B020`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnNewConnectionState` | method |  |  | `0x140131250` | 0xe |
| `Start` | method | 0 | 200 | `0x14082B350` |  |

### PHYSICS_MATERIAL (0x085E, registrar `0x1401B8310`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetSoftContact` | method |  |  | `0x1401B8980` |  |
| `SetSoftContact` | method |  |  | `0x1401B8780` | 0xd |

### PORTAL (0x0885, registrar `0x1402B4540`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetEnable` | method |  |  | `0x1402B7800` | 0xb |
| `SetGiTransitionDistance` | method |  |  | `0x1402B7620` | 0xd |

### RAISE_EVENT_COUNT_CONTROLLER (0x11E4, registrar `0x1407094E0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnEvent` | method |  |  | `0x140131250` | 0xe |
| `Start` | method | 0 | 200 | `0x1407097A0` |  |

### RAISE_EVENT_PER_ITEM_CONTROLLER (0x11E5, registrar `0x140709C40`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnEvent` | method |  |  | `0x140131250` | 0xe;0x1 |
| `Start` | method | 0 | 200 | `0x140709F70` |  |

### RELATIVE_ANIM_CORRECTOR_CONTROLLER (0x1237, registrar `0x14076E180`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Start` | method | 0 | 200 | `0x14076E7A0` |  |
| `Stop` | method | 0 | 242 | `0x14076E950` |  |

### SCENE_GLOBALS (0x089A, registrar `0x14023A630`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetCurrentFogType` | method |  |  | `0x140241190` | 0xe |
| `SetFogClusterFar` | method |  |  | `0x140241350` |  |

### SCENE_ZONE (0x087E, registrar `0x14020B670`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetCamera` | method |  |  | `0x14020D280` | 0x7d7 |
| `SetCameraNull` | method |  |  | `0x14020D4A0` |  |

### SCRIPT_ENTITY_CONTROLLER_TURN_TO_ABC (0x0FB0, registrar `0x140782570`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `Play` | method |  |  | `0x1407828A0` |  |

### SCRIPT_FRAMEWORK_ENTITY_CONTROLLER_ABC (0x1134, registrar `0x140745190`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnStop` | method |  |  | `0x140131250` |  |
| `Stop` | method | 0 | 242 | `0x1407452B0` |  |

### SCRIPT_SOUND_CONTROLLER_SOUND_BANK (0x122C, registrar `0x1409F7C90`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Load` | method |  |  | `0x1409F7FE0` |  |
| `OnLoaded` | method |  |  | `0x140131250` |  |

### SCRIPT_WIND (0x11BC, registrar `0x14070D170`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetActive` | method |  |  | `0x14070EE10` | 0xb |
| `SetActive` | method | 1 | 5862 | `0x14070EC10` | 0xb |
| `AddByName` | property |  |  |  | 0x10 |
| `AddEntity` | property |  |  |  | 0xfda;0x10 |
| `Old_SetDirectionNoise` | property |  |  |  | 0xd |
| `Old_SetDirectionResponse` | property |  |  |  | 0xd |
| `Old_SetGustDurationMax` | property |  |  |  | 0xd |
| `Old_SetGustDurationMin` | property |  |  |  | 0xd |
| `Old_SetGustProbability` | property |  |  |  | 0xd |
| `Old_SetGustStrengthMax` | property |  |  |  | 0xd |
| `Old_SetGustStrengthMin` | property |  |  |  | 0xd |
| `Old_SetStrengthForce` | property |  |  |  | 0xd |
| `Old_SetStrengthNoise` | property |  |  |  | 0xd |
| `Old_SetStrengthResponse` | property |  |  |  | 0xd |
| `RemoveByName` | property |  |  |  | 0x10 |
| `RemoveEntity` | property |  |  |  | 0xfda;0x10 |
| `SetDirection` | property |  |  |  | 0xd |
| `SetDirectionVariation` | property |  |  |  | 0xd |
| `SetRadial` | property |  |  |  | 0xb |
| `SetRadialAxisDir` | property |  |  |  | 0xd |
| `SetRadialAxisUp` | property |  |  |  | 0xd |
| `SetRadialCenter` | property |  |  |  | 0xd |
| `SetStrengthLocalRef` | property |  |  |  | 0xd |
| `SetStrengthVariation` | property |  |  |  | 0xd |

### SEQUENCE_CONTROLLER_INSTANTIATE (0x1038, registrar `0x14070F640`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnInstantiated` | method |  |  | `0x140131250` | 0x1197 |
| `Start` | method | 0 | 200 | `0x14070F980` |  |

### SHADER_ABC (0x0853, registrar `0x140224520`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetBlendingMode` | method |  |  | `0x140224610` | 0xe |
| `SetTransparencyPriority` | method |  |  | `0x1402247F0` | 0xe |

### SPOT_LIGHT (0x0800, registrar `0x140282B80`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetInnerAngle` | method |  |  | `0x140285CF0` |  |
| `SetOuterAngle` | method |  |  | `0x140285B00` | 0xd |

### STORYBOARD_ELEMENT (0x107F, registrar `0x140A10FC0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetSceneList` | method |  |  | `0x140A11770` | 0x23 |
| `SetSceneList` | method |  |  | `0x140A11530` |  |

### SUBMARINE_GAMEPLAY_INPUT (0x11FD, registrar `0x140B4E760`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddEngineLoopSound` | method |  |  | `0x140B4E9E0` | 0xe;0x10;0xb;0xd |
| `SetEngineGroupId` | method |  |  | `0x140B4EB20` | 0xe |

### THOUGHT_SERVICE (0x0FF5, registrar `0x140B6C880`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x140B6CCE0` |  |
| `SetBreakOutConfig` | method |  |  | `0x140B6CAC0` | 0xfcf |

### THOUGHT_TASK_CONFIG (0x1156, registrar `0x140B59370`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x140B59690` |  |
| `Duplicate` | method |  |  | `0x140B59860` | 0x1156 |

### UI_MENU_ENTITY_ANIM_CLAMP (0x0FFF, registrar `0x1408DCB50`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetReference` | method |  |  | `0x1408DD0D0` | 0x1 |
| `SetReference` | method |  |  | `0x1408DD090` | 0x1 |

### VIEWPORT_CONTROLLER_FADE (0x10B2, registrar `0x14095D8D0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x14095DD40` |  |

### VIEWPORT_CONTROLLER_FADE_OPACITY (0x10B3, registrar `0x14095E700`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `OnFinish` | method |  |  | `0x140131250` |  |
| `Start` | method | 0 | 200 | `0x14095EAE0` |  |

### ZONE_SHAPE_SPHERE (0x108F, registrar `0x1408DA910`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetCenter` | method |  |  | `0x1408DB2E0` |  |
| `SetCenter` | method |  |  | `0x1408DB090` | 0x19 |

### ACTION3D_BEHAVIOR_CATT_CONFIG_CI (0x125D, registrar `0x14087C210`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Duplicate` | method |  |  | `0x14087C530` | 0x125d |

### ACTION3D_BEHAVIOR_CONFIG_ABC_CI (0x1009, registrar `0x14087C750`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x14087C900` |  |

### ACTION3D_BEHAVIOR_INPUT_CONFIG_CI (0x125C, registrar `0x14087E520`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Duplicate` | method |  |  | `0x14087E860` | 0x125c |

### ACTION3D_BEHAVIOR_NONE_CONFIG_CI (0x1259, registrar `0x14087EC10`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Duplicate` | method |  |  | `0x14087EE90` | 0x1259 |

### ACTION3D_BEHAVIOR_TIMER_CONFIG_CI (0x125B, registrar `0x14087F260`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Duplicate` | method |  |  | `0x14087F550` | 0x125b |

### ACTION3D_INPUT_CATT_CONFIG_CI (0x1262, registrar `0x140881960`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Duplicate` | method |  |  | `0x140881D60` | 0x1262 |

### ACTION3D_INPUT_CONFIG_ABC_CI (0x1017, registrar `0x140881F80`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x140882130` |  |

### ACTION3D_INPUT_HOLD_CONFIG_CI (0x125F, registrar `0x140883340`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Duplicate` | method |  |  | `0x140883770` | 0x125f |

### ACTION3D_INPUT_MASH_CONFIG_CI (0x1261, registrar `0x140884A30`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Duplicate` | method |  |  | `0x140884E20` | 0x1261 |

### ACTION3D_INPUT_NONE_CONFIG_CI (0x126A, registrar `0x140885240`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Duplicate` | method |  |  | `0x1408854B0` | 0x126a |

### ACTION3D_INPUT_PRESSURE_CONFIG_CI (0x125E, registrar `0x140886720`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Duplicate` | method |  |  | `0x140886AB0` | 0x125e |

### ACTION3D_INPUT_TOUCH_BRUSH_CONFIG_CI (0x1265, registrar `0x140886FC0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Duplicate` | method |  |  | `0x1408873F0` | 0x1265 |

### ACTION3D_INPUT_TOUCH_PINCH_CONFIG_CI (0x1266, registrar `0x140887880`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Duplicate` | method |  |  | `0x140887CE0` | 0x1266 |

### ACTION3D_INPUT_TOUCH_SWIPE_CONFIG_CI (0x1264, registrar `0x1408881F0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Duplicate` | method |  |  | `0x140888660` | 0x1264 |

### ACTION3D_INPUT_WHEEL_CONFIG_CI (0x1260, registrar `0x140888A30`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Duplicate` | method |  |  | `0x140889C30` | 0x1260 |

### BASIC_GIZMO (0x1007, registrar `0x140896B40`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AssociateToEntity` | method |  |  | `0x140896D80` | 0xfda |

### CAMERA (0x07D7, registrar `0x1401E4FB0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetColorGradingParameters` | method |  |  | `0x1401E77D0` | 0x19;0xd;0xe |

### CAMERA_BEHAVIOR_ATTACH (0x1068, registrar `0x140977420`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `CopyFromEngineCamera` | method |  |  | `0x140977780` | 0x7d7 |

### CAMERA_SHADER (0x087D, registrar `0x1401E0700`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetProperty` | method |  |  | `0x1401E0920` | 0x10;0xd |

### CONTROLLER_ENTITY_FOLLOW (0x0FE5, registrar `0x140761E40`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Start` | method | 0 | 200 | `0x140762350` |  |

### CONTROLLER_ENTITY_ORIENT_TO_TARGET (0x120B, registrar `0x140767A50`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Start` | method | 0 | 200 | `0x1407684B0` |  |

### DISPLAY_WINDOW (0x0868, registrar `0x1401579B0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `CreateWindow` | method |  |  | `0x140157B40` | 0x10;0xe |

### DISTANCE_TRACKER_CONTROLLER (0x0FB7, registrar `0x140769C70`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Start` | method | 0 | 200 | `0x140769FA0` |  |

### FX_CLOCK (0x040A, registrar `0x1406A58D0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Reset` | method |  |  | `0x1406A5A90` |  |

### FX_CLOCK_MANAGER (0x040B, registrar `0x1406A5EE0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetGameClock` | method |  |  | `0x1406A60B0` | 0xe;0x40a |

### GAMEPLAY_GRID_SETTINGS (0x0FB5, registrar `0x140A97CC0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x140A99560` |  |

### GENERIC_PATH (0x1126, registrar `0x14092E590`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `GetEnableDisplayDebug` | method |  |  | `0x14092F450` | 0xb |
| `Hide` | property | 0 | 3220 |  | 0x1078 |
| `SetEnableDisplayDebug` | property |  |  |  | 0xb |
| `Show` | property | 0 | 3556 |  | 0x1078 |

### IHM_ELEMENT_RECT (0x0831, registrar `0x14018A1C0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetRelativePosition` | method |  |  | `0x14018A290` | 0xd |

### IK_QUADRIPED_CONTROLLER (0x1205, registrar `0x140A590E0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Start` | method | 0 | 200 | `0x140A59390` |  |

### INPUT_SERVICE (0x1215, registrar `0x14094BAE0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ResetDeviceOrientation` | method |  |  | `0x14094BC80` | 0xe |

### MOTION_PLANNING_COM_PARAMS (0x1282, registrar `0x140A42620`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `ApplyToEntity` | method |  |  | `0x140A42900` | 0xfda;0xb |

### PARTICLE_COLLIDER (0x088E, registrar `0x14029C070`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetActive` | method | 1 | 5862 | `0x14029D6D0` | 0xb |

### PARTICLE_SHAPE (0x07E4, registrar `0x1402AE320`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetMotionEquation` | method |  |  | `0x1402B27D0` | 0xd |

### PHYSICS_MATERIAL_CONTAINER (0x0818, registrar `0x1401B8CB0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `AddMaterial` | method |  |  | `0x1401B8F00` | 0x85e |

### PHYSICS_STATE (0x07DE, registrar `0x1401BE720`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x1401BE8D0` |  |

### PT_PROP_ARCHETYPE (0x10EF, registrar `0x140CE3EF0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x140CE4230` |  |

### ROOT_AIM_CONTROLLER (0x1258, registrar `0x140A43FB0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Start` | method | 0 | 200 | `0x140A44370` |  |

### SCRIPT_ENTITY_CONTROLLER_SKELETON_MAPPING (0x11CA, registrar `0x140781AF0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Play` | method |  |  | `0x140781FB0` |  |

### SCRIPT_LOCATOR (0x11DA, registrar `0x1408BD750`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Set` | method | 7 | 9 | `0x1408BDD10` | 0xd |

### SCRIPT_TOOLS (0x1013, registrar `0x14070A130`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `StringReplace` | method |  |  | `0x14070A310` | 0x10 |

### SHADER_COLOR_PER_VERTEX (0x0854, registrar `0x140224C50`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetEngineTextureABC` | method |  |  | `0x140224F90` | 0x858 |

### SKELETON_MAPPING_CONFIG (0x11C9, registrar `0x1407844D0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetBoneMapping` | method |  |  | `0x140784C50` | 0x10;0xb;0xd |

### SYNCHRONIZE_ENTITY_POSITIONS_CONTROLLER (0x11C2, registrar `0x14088DA50`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Start` | method | 0 | 200 | `0x14088DEC0` |  |

### THOUGHT_LAYOUT_CONFIG (0x0FC4, registrar `0x140B69AD0`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Reset` | method |  |  | `0x140B6AD20` |  |

### THOUGHT_LIST_CONFIG (0x0FEC, registrar `0x140B57180`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x140B57870` |  |

### UI_MENU_ENTITY_ANIM_ABC (0x0FEF, registrar `0x1408DC680`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `Clear` | method | 0 | 11 | `0x1408DC7A0` |  |

### VARIABLE_HARDCODED_CONNECTOR (no class id, registrar `0x1404DE600`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `SetHardcodedType` | method |  |  | `0x1404DE980` | 0xe |

### VIEWPORT_LIST (0x081D, registrar `0x140177C10`)

| Method | Kind | Arity | Sites | Handler | Types |
|---|---|---:|---:|---|---|
| `PushOnTop` | method |  |  | `0x140177DC0` | 0x7f0 |
