-- Generated from ScriptApiRegistry and TypeRegistry.
-- How a material's base colour alpha is used (the glTF 2.0 alpha modes).
export type AlphaMode = "Opaque" | "Mask" | "Blend"

-- What an Animator does with its skeleton's root motion.
export type AnimatorRootMotion = "None" | "Apply" | "Extract"

-- How edges are anti-aliased.
export type AntiAliasing = "None" | "Fxaa" | "Taa"

-- What asset.create makes.
export type AssetCreateType = "Material" | "Scene" | "Prefab" | "SoundEffect" | "Folder" | "SpriteSheet" | "Tilemap" | "StringTable" | "Heightfield" | "Foliage"

-- Where an asset is in its life (§7.2).
export type AssetState = "Unloaded" | "Loading" | "Loaded" | "Failed"

-- The kind of a loadable asset (§7.1).
export type AssetType = "None" | "Scene" | "Prefab" | "Mesh" | "Material" | "Texture" | "Environment" | "AudioClip" | "Script" | "Font" | "Replay" | "SpriteSheet" | "Tilemap" | "StringTable" | "Skeleton" | "AnimationClip" | "IrradianceVolume" | "Lut" | "Heightfield" | "NavMesh" | "Foliage"

-- How a spatial sound's volume falls off with distance.
export type Attenuation = "None" | "Inverse" | "Linear" | "Exponential"

-- The state of the audio engine's playback device.
export type AudioDeviceState = "None" | "Running" | "Recreating" | "Failed"

-- The mixer group a sound plays in.
export type AudioGroup = "Music" | "Sfx" | "Ui" | "Ambience"

-- What a crossed collider lets a sound through.
export type AudioOccluderMaterial = "Custom" | "Stone" | "Wood" | "Glass" | "Cloth" | "Metal"

-- The reverb an AudioReverbZone stands for.
export type AudioReverbPreset = "Custom" | "OpenAir" | "Cave" | "Hall" | "Room" | "Underwater"

-- Whether an imported audio clip decodes when it loads or streams while it plays.
export type AudioStreamMode = "Auto" | "Stream" | "Decode"

-- Who advances the audio engine's voices.
export type AudioTimeSource = "Device" | "Simulation" | "Host"

-- The volume of an AudioReverbZone.
export type AudioZoneShape = "Box" | "Sphere"

-- How a rigid body moves.
export type BodyType = "Static" | "Kinematic" | "Dynamic"

-- How a camera target's texture view is post-processed.
export type CameraTargetPath = "Simple" | "Full"

-- What a camera draws behind the scene's geometry.
export type ClearMode = "Skybox" | "Color"

-- Who issued an undoable command.
export type CommandOrigin = "User" | "Agent"

-- Native cursor visibility and capture.
export type CursorMode = "Normal" | "Hidden" | "Locked"

-- How many taps a camera lens's depth-of-field blur gathers.
export type DepthOfFieldQuality = "Low" | "Medium" | "High"

-- How serious a diagnostic is.
export type DiagnosticSeverity = "Warning" | "Error"

-- The kind of an engine event (§4.9).
export type EngineEventType = "EntityCreated" | "EntityDestroyed" | "ComponentChanged" | "SceneOpened" | "SceneChangedOnDisk" | "PlayStateChanged" | "AssetReloaded" | "AssetImportFailed" | "ScriptErrorRaised" | "DiagnosticsChanged" | "AutomationClientDisconnected" | "GpuDeviceLost" | "SceneActivated" | "SceneClosed"

-- The build configuration an export targets (§2.2).
export type ExportConfiguration = "Debug" | "Release" | "Dist"

-- A step of an export (§14.2), in the order the steps run.
export type ExportPhase = "Validate" | "Cook" | "WritePaks" | "NativeBuild" | "CopyRuntime" | "PatchResources" | "WriteManifest" | "Sign" | "SmokeTest" | "FeatureTest" | "MoveToOutput" | "Done"

-- Why an export put an asset into its paks (the first reason its walk found).
export type ExportReachReason = "StartScene" | "BuildScene" | "Testing" | "Dependency" | "LiteralLoad" | "Required" | "ComputedLoad"

-- How the image is exposed.
export type ExposureMode = "Manual" | "Auto"

-- The underlying reflected value kind.
export type FieldType = "Bool" | "Int32" | "UInt32" | "Float" | "Vec2" | "Vec3" | "Vec4" | "Quat" | "Color3" | "Color4" | "Bool3" | "String" | "EntityRef" | "AssetRef" | "Enum" | "Array" | "Struct" | "Map" | "Variant"

-- What physics state an entity fingerprint holds (Entity:GetFingerprint, Scene.GetFingerprints).
export type FingerprintBody = "Full" | "Pose" | "None"

-- The static collider each instance of a foliage layer gives its Foliage's physics bodies.
export type FoliageCollider = "None" | "Capsule" | "Box" | "Mesh"

-- What a foliage stroke does to one layer of a Foliage.
export type FoliageTool = "Fill" | "Paint" | "Place" | "Erase" | "Snap" | "Clear"

-- Up-positive stick axes and zero-to-one triggers.
export type GamepadAxis = "LeftX" | "LeftY" | "RightX" | "RightY" | "LeftTrigger" | "RightTrigger"

-- Gamepad button positions.
export type GamepadButton = "South" | "East" | "West" | "North" | "LeftBumper" | "RightBumper" | "Back" | "Start" | "Guide" | "LeftThumb" | "RightThumb" | "DPadUp" | "DPadRight" | "DPadDown" | "DPadLeft"

-- Where an imported glTF mesh's further levels of detail come from.
export type GltfLodSource = "None" | "FromGltf" | "Generate"

-- Where the graph editor's node menu lists a node kind.
export type GraphNodeCategory = "Event" | "Flow" | "Member" | "Operator" | "Call" | "Property" | "Constant"

-- Whether a graph pin takes or gives its value.
export type GraphPinDirection = "Input" | "Output"

-- What a graph pin carries.
export type GraphPinType = "Exec" | "Any" | "Bool" | "Number" | "String" | "Vector" | "Color" | "Quat" | "Entity" | "Asset" | "Enum" | "Object"

-- The kind of a graph field, variable or method parameter or result: its Luau Field constructor, or Any.
export type GraphValueKind = "Number" | "Integer" | "Bool" | "String" | "Vector" | "Color" | "Quat" | "Entity" | "Asset" | "Enum" | "Array" | "Any"

-- How an input action reads its controls.
export type InputActionType = "Button" | "Axis"

-- The devices a pressed control comes from.
export type InputDevice = "Key" | "Mouse" | "Gamepad"

-- The state of a button-like input event (§13.6).
export type InputEventState = "Down" | "Up" | "Tap"

-- The type of an input event (§13.6).
export type InputEventType = "Action" | "Key" | "MouseButton" | "MouseMove" | "MouseDelta" | "Scroll" | "GamepadButton" | "GamepadAxis" | "Text" | "Signal"

-- Start a fresh recording or stop and save it.
export type InputRecordAction = "Start" | "Stop"

-- Which way a joint's motor may push.
export type JointMotorDirection = "Both" | "Positive" | "Negative"

-- What a joint's motor does: a HingeJoint's, SliderJoint's or PathJoint's, a SwingTwistJoint's swing and twist motors, and each SixDofJoint axis's.
export type JointMotorMode = "Off" | "Velocity" | "Position"

-- How a SwingTwistJoint or SixDofJoint limits its swing.
export type JointSwingType = "Cone" | "Pyramid"

-- Which joint component a joint is (physics.jointInfo's type).
export type JointType = "Hinge" | "Slider" | "Distance" | "Fixed" | "Point" | "SwingTwist" | "Cone" | "SixDof" | "Path" | "Pulley" | "Gear" | "RackAndPinion"

-- Keyboard keys by their US-layout position.
export type Key = "Space" | "Apostrophe" | "Comma" | "Minus" | "Period" | "Slash" | "D0" | "D1" | "D2" | "D3" | "D4" | "D5" | "D6" | "D7" | "D8" | "D9" | "Semicolon" | "Equal" | "A" | "B" | "C" | "D" | "E" | "F" | "G" | "H" | "I" | "J" | "K" | "L" | "M" | "N" | "O" | "P" | "Q" | "R" | "S" | "T" | "U" | "V" | "W" | "X" | "Y" | "Z" | "LeftBracket" | "Backslash" | "RightBracket" | "GraveAccent" | "World1" | "World2" | "Escape" | "Enter" | "Tab" | "Backspace" | "Insert" | "Delete" | "Right" | "Left" | "Down" | "Up" | "PageUp" | "PageDown" | "Home" | "End" | "CapsLock" | "ScrollLock" | "NumLock" | "PrintScreen" | "Pause" | "F1" | "F2" | "F3" | "F4" | "F5" | "F6" | "F7" | "F8" | "F9" | "F10" | "F11" | "F12" | "F13" | "F14" | "F15" | "F16" | "F17" | "F18" | "F19" | "F20" | "F21" | "F22" | "F23" | "F24" | "F25" | "Keypad0" | "Keypad1" | "Keypad2" | "Keypad3" | "Keypad4" | "Keypad5" | "Keypad6" | "Keypad7" | "Keypad8" | "Keypad9" | "KeypadDecimal" | "KeypadDivide" | "KeypadMultiply" | "KeypadSubtract" | "KeypadAdd" | "KeypadEnter" | "KeypadEqual" | "LeftShift" | "LeftControl" | "LeftAlt" | "LeftSuper" | "RightShift" | "RightControl" | "RightAlt" | "RightSuper" | "Menu"

-- What a 2D light lights.
export type Light2DType = "Point" | "Global"

-- The logger an entry came from.
export type LogChannel = "Engine" | "App" | "Script"

-- The level of a log entry.
export type LogLevel = "Trace" | "Info" | "Warn" | "Error" | "Critical"

-- How a moving body is checked for collisions between steps.
export type MotionQuality = "Discrete" | "LinearCast"

-- Mouse button names.
export type MouseButton = "Left" | "Right" | "Middle" | "Button4" | "Button5" | "Button6" | "Button7" | "Button8"

-- What a type of a game's native module is.
export type NativeTypeRole = "Component" | "Resource"

-- How the engine moves a NavAgent at its avoidance velocity each tick.
export type NavAgentMove = "Engine" | "Character" | "Report"

-- What a NavModifier does to the navigation mesh inside its box.
export type NavModifierKind = "NotWalkable" | "Cost" | "HeightBands"

-- The shape of a NavObstacle.
export type NavObstacleShape = "Cylinder" | "Box"

-- How a particle's quad is laid in the world.
export type ParticleAlignment = "Camera" | "Velocity" | "Flat"

-- How a particle's colour reaches the image.
export type ParticleBlend = "Alpha" | "Additive"

-- What a ParticleWorld does to a particle that reaches the ground.
export type ParticleCollisionResponse = "Kill" | "Bounce"

-- Where a ParticleEmitter's new particles start and which way they move.
export type ParticleEmitterShape = "Point" | "Sphere" | "Cone" | "Box"

-- Which frame of a ParticleLook's flipbook range a particle shows.
export type ParticleFrameMode = "OverLife" | "Random"

-- Whether a ParticleLook's particles take the view's lights.
export type ParticleLighting = "Unlit" | "Lit"

-- Which space a ParticleEmitter's live particles move in.
export type ParticleSimulationSpace = "World" | "Local"

-- What a PathJoint does with its body's rotation.
export type PathJointRotation = "Free" | "AroundTangent" | "AroundNormal" | "AroundBinormal" | "ToPath" | "Fixed"

-- The shape of a 2D overlap query.
export type Physics2DQueryShape = "Circle" | "Box"

-- Why a physics body exists (§5.3 composition rules).
export type PhysicsBodyOrigin = "RigidBody" | "ImplicitStatic" | "ImplicitSensor" | "Character" | "Foliage"

-- How a play session runs (§5.6).
export type PlayMode = "Play" | "Simulate"

-- The play state, in the vocabulary of _meta.playState.
export type PlayRunState = "Edit" | "Play" | "Simulate" | "Paused"

-- Which ticks of a play.step extract the play scene's game view (its primary camera) for rendering.
export type PlayStepRender = "Every" | "Last" | "None"

-- What a prefab override changes on one prefab entity of an instance.
export type PrefabOverrideKind = "Field" | "AddComponent" | "RemoveComponent" | "EntityKey" | "RemoveEntity"

-- What a new project starts with.
export type ProjectTemplate = "Empty" | "Basic3D"

-- How a camera projects the scene onto the screen.
export type ProjectionType = "Perspective" | "Orthographic"

-- What a view renders instead of the lit image (a debug view).
export type RenderDebugView = "Lit" | "Albedo" | "Normals" | "Roughness" | "Metallic" | "Emissive" | "AO" | "ShadowCascades" | "Overdraw" | "LightCount"

-- The form of a recording's divergence record, which names what diverged when a replay's state hash differs.
export type ReplayDivergence = "Sketch" | "Exact"

-- How an entity a failed replay names differs from its recording.
export type ReplayDivergenceKind = "Changed" | "Added" | "Removed"

-- Which save-data store savedata.get reads.
export type SaveDataTarget = "Editor" | "Play"

-- What scene.diff compares the open scene with.
export type SceneDiffAgainst = "Saved" | "Revision"

-- How one entity changed.
export type SceneEntityChangeKind = "Created" | "Destroyed" | "Modified"

-- Which scene a request reads or changes (§13.4 "Target").
export type SceneTarget = "Edit" | "Play"

-- What a new scene starts with.
export type SceneTemplate = "Empty"

-- How scene.tree reports the hierarchy.
export type SceneTreeFormat = "Text" | "Json"

-- The scene and VM used by script.eval.
export type ScriptEvaluationContext = "Edit" | "Play"

-- Authenticated kind of the script's load-time return value.
export type ScriptKind = "Behaviour" | "Module" | "TestSuite"

-- The shipped template used to create a source file.
export type ScriptTemplate = "Behaviour" | "Module" | "Test"

-- What one axis of a SixDofJoint allows.
export type SixDofAxisMode = "Free" | "Limited" | "Fixed"

-- The oscillator of a sound effect layer.
export type SoundWave = "Sine" | "Square" | "Triangle" | "Saw" | "Noise"

-- Coordinates relative to the entity's orientation or the world axes.
export type Space = "Local" | "World"

-- The sample count of screen-space ambient occlusion (GTAO).
export type SsaoQuality = "Low" | "Medium" | "High"

-- The part of the hierarchy a Static component covers.
export type StaticScope = "Subtree" | "EntityOnly" | "NotStatic"

-- What loads a SubScene anchor's island.
export type SubSceneMode = "Manual" | "Distance"

-- Where a SubScene anchor's island is; written by the engine only.
export type SubSceneState = "Unloaded" | "Preparing" | "Loaded" | "Unloading" | "Failed"

-- What a terrain stroke does.
export type TerrainTool = "Raise" | "Lower" | "Smooth" | "Flatten" | "Paint" | "Hole" | "Fill"

-- How much state the cases of a test suite share.
export type TestIsolation = "Suite" | "Case"

-- A run mode a test suite runs in.
export type TestMode = "Editor" | "Release" | "Dist"

-- A suite's PauseOnError override. A script error never pauses a test run, so no value changes the run's time.
export type TestPauseOnError = "Inherit" | "Pause" | "Continue"

-- How the lines of a text element are aligned to each other.
export type TextAlignment = "Left" | "Center" | "Right" | "Start" | "End"

-- Where a text element is placed.
export type TextSpace = "Screen" | "World"

-- Whether an imported texture or environment is stored block-compressed for the GPU.
export type TextureCompression = "Auto" | "None"

-- The texture coordinates a material map samples (glTF textureInfo.texCoord).
export type TextureCoordinateSet = "UV0" | "UV1"

-- How a texture's texels are interpreted.
export type TextureUsage = "Color" | "Linear" | "NormalMap"

-- The curve that maps HDR scene colours to the display.
export type Tonemapper = "AgX" | "ACES" | "PbrNeutral" | "Linear"

-- How a Trail's ribbon is laid.
export type TrailAlignment = "Camera" | "Surface"

-- What a Trail's width and colour keys' Time measures.
export type TrailCurveAxis = "Age" | "Length"

-- When a Trail records a new point.
export type TrailSpacing = "Distance" | "Time"

-- How a Trail's texture runs along it.
export type TrailTextureMode = "Stretch" | "Tile"

-- Where a UI canvas is drawn: over the scene image, or in the world.
export type UiCanvasRenderMode = "Screen" | "World"

-- Where each child of a container sits across its main axis.
export type UiCrossAlignment = "Start" | "Center" | "End" | "Stretch"

-- How a UI image samples its texture.
export type UiImageFilter = "Point" | "Linear"

-- How a UI image fills its element's rectangle.
export type UiImageType = "Simple" | "Sliced"

-- The main axis of a UI layout container.
export type UiLayoutDirection = "Horizontal" | "Vertical" | "HorizontalReverse"

-- How a UI layout container places its children.
export type UiLayoutKind = "Stack" | "Grid" | "Flex"

-- Where a container's children sit along its main axis when they do not fill it.
export type UiMainAlignment = "Start" | "Center" | "End"

-- The shape a UI mask clips its element's descendants to.
export type UiMaskShape = "Rectangle" | "Ellipse" | "Image"

-- How a UI canvas maps its units to scene pixels.
export type UiScaleMode = "ConstantPixelSize" | "MatchHeight"

-- Where a UI text block sits in its element's rectangle.
export type UiTextVerticalAlignment = "Top" | "Middle" | "Bottom"

-- The UI widget ui.createWidget builds.
export type UiWidgetKind = "Canvas" | "Panel" | "Image" | "Text" | "Button" | "Toggle" | "Slider" | "ScrollView" | "TextInput"

-- What project.validate checks.
export type ValidationScope = "Project" | "Scene"

-- Whether a WheeledVehicle's gears change by themselves.
export type VehicleTransmissionMode = "Auto" | "Manual"

-- How a WheeledVehicle's wheels find the ground under them.
export type VehicleWheelCast = "Ray" | "Sphere" | "Cylinder"

-- Which view viewport.screenshot renders.
export type ViewportView = "Scene" | "Game"

-- The size of a VolumetricFog's froxels and the number of its depth slices.
export type VolumetricFogQuality = "Low" | "Medium" | "High" | "Ultra"

-- What a Water covers.
export type WaterShape = "Ocean" | "Rectangle"

-- What a Weather lets fall round the camera.
export type WeatherPrecipitation = "None" | "Rain" | "Snow"

-- What a world pause does to the world's playing voices, those of every group but Music and Ui (the Sfx and Ambience groups'); the Music and Ui groups' play on either way.
export type WorldPauseSounds = "Pause" | "Finish"

-- An animation clip's named event that an Animator layer's time passed: its name, the 1-based layer, the layer's clip and the event's time in it.
export type AnimationEvent = {Name: string, Layer: number, Clip: AssetRef, Time: number}

-- A group's filter as scripts last asked for it with Audio.SetGroupFilter: its cutoffs in Hz, 0 for a section that is off.
export type AudioFilter = {LowPass: number, HighPass: number}

-- Audio.SetGroupFilter's filter: LowPass and HighPass, cutoffs in Hz (10 to 20000; nil or 0 is off), and Seconds, the ramp to them (0 to 60; default 0, at once). No other key is accepted.
export type AudioFilterOptions = {LowPass: number?, HighPass: number?, Seconds: number?}

-- How a sound reaches the listener through walls and rooms (Audio.GetPropagation): Gain, its level (0 to 1); LowPass, the cutoff in Hz it is muffled to (0 none); Distance, the path's length in metres; Position, where it is heard from (the point itself, or along the doorway its path enters the listener's room through, at the path's length); Portal, that doorway's AudioPortal (nil for the direct path); Direct, whether it came straight through the walls between.
export type AudioPropagation = {Gain: number, LowPass: number, Distance: number, Position: vector, Portal: Entity?, Direct: boolean}

-- First contact from the receiving body's side, with collider identities for compounds.
export type CollisionContact = {Point: vector, Normal: vector, RelativeSpeed: number, Collider: Entity, OtherCollider: Entity}

-- One video mode of the monitor: its size in pixels and refresh rate in Hz.
export type DisplayMode = {Width: number, Height: number, RefreshRate: number}

-- A window's display settings: WindowMode Windowed, Borderless or Exclusive; the window's size in screen units (the video mode's in the full-screen modes); the refresh rate of a full-screen mode (0 windowed); and vertical sync.
export type DisplaySettings = {WindowMode: "Windowed" | "Borderless" | "Exclusive", Width: number, Height: number, RefreshRate: number, VSync: boolean}

-- A request of Application.SetDisplaySettings: the DisplaySettings members to change; a member left out keeps its current value.
export type DisplaySettingsRequest = {WindowMode: ("Windowed" | "Borderless" | "Exclusive")?, Width: number?, Height: number?, RefreshRate: number?, VSync: boolean?}

-- Editor metadata and numeric validation bounds for a field.
export type FieldOptions = {Min: number?, Max: number?, Step: number?, Tooltip: string?}

-- What a fingerprint covers: Subtree the entity and its descendants (default false: the entity alone); Include only these components and Exclude these, by registry name, at most 64 each (default: every component, unknown preserved ones included); Members its name, parent, active flag and tags (default true); Body its physics state, Full (the default), Pose or None.
export type FingerprintOptions = {Subtree: boolean?, Include: {string}?, Exclude: {string}?, Members: boolean?, Body: FingerprintBody?}

-- The game's version (Application.GetGameVersion): the project's Export.Version and its three parts, the export's build label ("" without one and in the editor), Development (true in the editor, false in an exported game), the engine version Application.GetVersion returns and the running binary's build id.
export type GameVersion = {Version: string, Major: number, Minor: number, Patch: number, Label: string, Development: boolean, EngineVersion: string, Build: string}

-- A gamepad's running rumble request (Input.GetGamepadRumble): the low-frequency (left) and high-frequency (right) motor speeds from 0 to 1, and the seconds left at the fixed rate.
export type GamepadRumble = {Low: number, High: number, Remaining: number}

-- An input action's bindings in force (Input.GetBindings), by canonical binding name: a Button action's Bindings; an Axis action's Positive and Negative keys and buttons, its Gamepad axis (empty for none) and whether Invert flips that axis. The lists of the other type are empty.
export type InputBindings = {Type: "Button" | "Axis", Bindings: {string}, Positive: {string}, Negative: {string}, Gamepad: string, Invert: boolean}

-- A rebinding of Input.SetBindings: the InputBindings members to replace, each list at most 32 binding names; a member left out keeps its value in force. An action keeps its type.
export type InputBindingsRequest = {Bindings: {string}?, Positive: {string}?, Negative: {string}?, Gamepad: string?, Invert: boolean?}

-- Audio.PlayMusic's options: Volume, the music's linear level (0 to 1; default 1; louder music raises the Music group with SetGroupVolume); FadeSeconds, the fade to it (0 to 60; default 0, at once); Loop (default true), which loops the clip after its intro; Intro, a clip played once before the clip, which follows it from the first frame after its last (both of one sample rate, channel count and sample format: two sound effects or two imported files); Pitch, a multiplier of the clip's speed (0.01 to 16; default 1): a voice that starts plays at it and the music already playing takes it at once, while a voice fading out keeps its own (ramp the Music group with SetGroupPitch to slide it). No other key is accepted.
export type MusicOptions = {Volume: number?, FadeSeconds: number?, Loop: boolean?, Intro: AssetRef?, Pitch: number?}

-- The session's music as scripts last asked for it with Audio.PlayMusic: its clip, intro, Volume, Loop and Pitch.
export type MusicState = {Clip: AssetRef, Intro: AssetRef?, Volume: number, Loop: boolean, Pitch: number}

-- An agent type of the scene's navigation mesh as it was baked: its name, clearance, headroom, steepest slope (degrees) and highest step, in metres.
export type NavigationAgentType = {Name: string, Radius: number, Height: number, MaxSlope: number, MaxStep: number}

-- An off-mesh link a path crosses: corners[Corner] is where it starts and corners[Corner + 1] where it ends, Link the NavLink's entity and Kind its Kind (Jump, Leap, Drop), so the script plays the leap. A link of a world's SubScene island, which the world's bake joins, names the id its placement under the anchor gives it, an entity that exists only while the island is loaded.
export type NavigationLinkCrossing = {Corner: number, Link: Entity, Kind: string}

-- A NavPassage a path crosses: corners[Corner] is the last corner before the path enters it, Passage its entity, Key its key and Open whether it was open when the path was found (a closed one is crossed with its key). Re-plan in OnNavPassageChanged when one changes.
export type NavigationPassageCrossing = {Corner: number, Passage: Entity, Key: string, Open: boolean}

-- A navigation query's options: MinY leaves out every polygon of the surface that dips below it (a tide's water line), so nothing the query returns lies below it. AroundObstacles, FindPath's only (the other queries refuse it), routes the path round the scene's NavObstacles where the way round is walkable (a parked vehicle in the open), also from a start or to a goal right beside one; an obstacle that closes the only way, or one the start or the goal lies in, leaves the path across it (mark a lane it may block with a ClosedByObstacles NavPassage). The walking queries' passage keys (FindPath, Raycast, RandomPoint's spread, IsReachable; ClosestPoint refuses them): Keys pass the closed NavPassages holding one of them, Avoid keeps out of the NavPassages holding one of them and AvoidPassages out of those NavPassages, open or not (each at most 32 entries, keys of 1 to 32 bytes), and Access adds that entity's NavAccess to them.
export type NavigationQueryOptions = {MinY: number?, AroundObstacles: boolean?, Keys: {string}?, Avoid: {string}?, AvoidPassages: {Entity}?, Access: Entity?}

-- A walk along the navigation surface: Clear when nothing blocks it, Point where it ends on the surface, the blocking edge's horizontal Normal (pointing back along the walk; zero when Clear) and the Fraction of the way it got in XZ.
export type NavigationRaycast = {Clear: boolean, Point: vector, Normal: vector, Fraction: number}

-- Audio.PlayOneShot's options: Pitch, a multiplier of the clip's speed (at least 0.01; default 1; played at its pitch times its group's, at most 16, as an AudioSource's Pitch); Occluded, whether a spatial one-shot is heard through walls and rooms as Audio.GetPropagation describes (default nil: the project's Audio.Occlusion.Enabled; a one-shot names no entity, so a collider its position lies inside muffles it: play it just outside the surface); LowPass and HighPass, the one-shot's own filter cutoffs in Hz (10 to 20000; nil or 0 is off; occlusion muffles further); Send, its reverb send, a multiplier of its group's (0 to 4; default 1). No other key is accepted.
export type OneShotOptions = {Pitch: number?, Occluded: boolean?, LowPass: number?, HighPass: number?, Send: number?}

-- The performance readout of Application.GetStats: frame-paced observations, never simulation state.
export type PerformanceStats = {RenderAvailable: boolean, GpuAvailable: boolean, Fps: number, CpuMilliseconds: number, GpuMilliseconds: number, VisibleLights: number, DroppedLights: number, ShadowedLights: number, DrawCalls: number, Triangles: number, Particles: number, SkinnedMeshes: number, Bodies: number, ActiveBodies: number, Entities: number, ScriptHeapBytes: number, MaxShadedLights: number, CachedPointShadows: number, CachedSpotShadows: number, SsrTiles: number, SsrTracedTiles: number, SsrTracedPixels: number, PlanarReflections: number, DroppedPlanarReflections: number, TransformsUpdated: number, EntitiesVisited: number, StaticCellRebuilds: number, StaticItems: number, StaticCellsVisible: number, SkyUpdates: number, LodCrossFades: number, DistanceCulledMeshes: number, WaterSurfaces: number, SubScenesLoaded: number, SubSceneEntities: number, FoliageInstances: number, FoliageInstancesVisible: number, TextureViews: number, DroppedTextureViews: number, ProcessHeapAvailable: boolean, ProcessHeapBytes: number, Voices: number, PhysicsCompositions: number, SubScenesPreparing: number, SubSceneStalls: number, SubSceneStallMilliseconds: number, ReleasedAssets: number}

-- A photo's options: its Width and Height in pixels (16 to 8192; one given, the other follows the view's aspect; neither, the view's size), Ui (true draws the Screen canvases too; World canvases are always drawn) and Camera (an entity with a Camera; the primary camera by default).
export type PhotoOptions = {Width: number?, Height: number?, Ui: boolean?, Camera: Entity?}

-- A photo's state: Pending until its image is written, Saved once it is, Failed or Unavailable with a reason.
export type PhotoStatus = "Pending" | "Saved" | "Failed" | "Unavailable"

-- A query hit distinguishes the collider entity from its body owner.
export type RaycastHit = {Entity: Entity, Body: Entity, Point: vector, Normal: vector, Distance: number}

-- Where a rope's cable touches a collider or another rope after the last physics step: the world point, the surface's normal (toward the cable), the collider's entity or the other rope's (nil when it is disabled or destroyed), the distance along the cable from its start in metres, and whether the taut cable wraps round it there, carrying its load along the wrapped path.
export type RopeContact = {Point: vector, Normal: vector, Entity: Entity?, Distance: number, Wrap: boolean}

-- Owned script diagnostic with exclusive occurrence cursor.
export type ScriptError = {id: number, kind: string, script: string, line: number, column: number, message: string, callback: string, entity: string, entityName: string, tick: number, count: number, jsonPointer: string, traceback: {{script: string, line: number, ["function"]: string}}}

-- Every behaviour instance owns an Entity identity and copies its declared field defaults.
export type ScriptInstance = {Entity: Entity}

-- The values contacts with a collider use: its ColliderSurface's friction and restitution and its surface velocity in world space (m/s), or its body's friction and restitution with no velocity. On a terrain cell, Layer is the cell's terrain layer (1-based) and Name that layer's Surface, whose Friction and Restitution then apply with no velocity; both are nil elsewhere, and Name for a layer without one.
export type SurfaceInfo = {Friction: number, Restitution: number, SurfaceVelocity: vector, Layer: number?, Name: string?}

-- Stereo RMS and absolute peak of the requested simulation sample interval.
export type TestAudioLevels = {RmsLeft: number, RmsRight: number, Peak: number}

-- An AudioSource's voice now: its engine handle as 16 hexadecimal digits, its position and length and the frame it started at, in its clip's frames, its filter's cutoffs (Hz, 0 off; an occluded voice's low-pass the lower of its own and its occlusion's) and reverb send, the pitch it plays at (its own times its group's, Audio.SetGroupPitch's ramp included), its gain (the level occlusion lets through, 0 to 1; 1 unoccluded) and, while it is occluded, the low-pass its occlusion muffles it to (Hz, 0 none), the length of the path it is heard along (metres) and the AudioPortal that path enters the listener's room through (nil for the direct path); 0, 0 and nil while it is not occluded.
export type TestAudioSource = {Voice: string, CursorFrames: number, LengthFrames: number, StartFrame: number, LowPass: number, HighPass: number, Send: number, Pitch: number, Gain: number, OcclusionLowPass: number, OcclusionDistance: number, OcclusionPortal: Entity?}

-- Positive tick timeout overriding the suite default.
export type TestCaseOptions = {TimeoutTicks: number?}

-- The last completed render extraction: its interpolation Alpha, and Frame, the number of extractions completed so far.
export type TestExtraction = {Alpha: number, Frame: number}

-- The session's music voice as of the last AudioUpdate phase: its engine handle as 16 hexadecimal digits, its clip, the intro it started with and whether it still plays it, its position and length in the frames of the clip it plays (the intro's while InIntro), its level and the music voices still fading out.
export type TestMusic = {Voice: string, Clip: AssetRef, Intro: AssetRef?, InIntro: boolean, CursorFrames: number, LengthFrames: number, FadeVolume: number, FadingOut: number}

-- The listener's reverb as the last AudioUpdate phase blended it from the scene's AudioReverbZones.
export type TestReverb = {RoomSize: number, Damping: number, Width: number, Wet: number}

-- Authenticated suite constructor result.
export type TestSuite = {Name: string, Body: () -> (), Options: TestSuiteOptions}

-- Default positive tick timeout for cases in a suite.
export type TestSuiteOptions = {CaseTimeoutTicks: number?}

-- A UI element's laid-out rectangle: its top-left (Min) and bottom-right (Max) corners as (x, y, 0), x right and y down, in scene pixels for an element of a Screen canvas and in its canvas's own pixels for one of a World canvas, and the canvas it belongs to (Canvas).
export type UiElementRect = {Min: vector, Max: vector, Canvas: Entity}

-- The surface of the water that holds a point: the Water's entity, the surface's world height, unit normal and velocity (with the current) under the point, and Depth, the height minus the point's y: positive under water.
export type WaterSample = {Water: Entity, Height: number, Normal: vector, Velocity: vector, Depth: number}

-- Poses a skeleton from layers of animation clips, blended by their weights, each fixed step; skinned meshes on the entity and below it follow.
declare extern type Animator with
	-- List the names of the Skeleton's joints in joint order (parents before their children), the names a BoneAttachment's Bone, an AnimatorIk and GetJointTransform take; it answers before the first pose. An empty list for a null Skeleton; an error names a Skeleton that does not load. [All modes; Runtime|Test; pure/read]
	GetJointNames: (self: Animator) -> {string}
	-- Read the world position and rotation of the skeleton's joint named joint in the pose of the last fixed step's AnimationSystem phase; nil, nil without a pose or such a joint, and the position with a nil rotation when a scale of 0 on the way (a clip scaling a joint to nothing) leaves the joint no rotation. [All modes; Runtime|Test; pure/read]
	GetJointTransform: (self: Animator, joint: string) -> (vector?, Quat?)
	-- Read the last fixed step's blended root motion in the entity's parent space: the translation RootMotion Apply adds to the Transform's Translation and the rotation it multiplies into Rotation; zero and identity without a pose or with RootMotion None. [All modes; Runtime|Test; pure/read]
	GetRootMotion: (self: Animator) -> (vector, Quat)
	-- The layers, at most eight, blended in order over the skeleton's rest pose. [All modes; Runtime|Test; pure/read; setter mutates]
	Layers: {{Clip: AssetRef?, Time: number, Speed: number, Weight: number, Loop: boolean, Additive: boolean}}
	-- Set the 1-based layer to play the clip from time seconds (0 when absent), keeping its Speed, Weight, Loop and Additive; the next index appends a layer with Speed 1, Weight 1 and Loop that is not additive. A layer beyond the next one or beyond 8, or a time below 0, raises an error. [All modes; Runtime|Test; mutates]
	Play: (self: Animator, layer: number, clip: AssetRef?, time: number?) -> ()
	-- Whether the layers' times advance each fixed step; the pose follows the times either way. [All modes; Runtime|Test; pure/read; setter mutates]
	Playing: boolean
	-- What happens to the skeleton's root motion: kept in the pose, applied to the entity or only reported. [All modes; Runtime|Test; pure/read; setter mutates]
	RootMotion: AnimatorRootMotion
	-- Set the 1-based layer's Weight, from 0 (no effect) to 1 (it overrides the layers before it on the paths its clip keys, or, for an Additive layer, adds its clip's whole difference from the clip's first frame); a crossfade tweens two layers' weights. A layer the Animator lacks or a weight outside [0, 1] raises an error. [All modes; Runtime|Test; mutates]
	SetWeight: (self: Animator, layer: number, weight: number) -> ()
	-- The skeleton the layers' clips pose; null poses nothing. [All modes; Runtime|Test; pure/read; setter mutates]
	Skeleton: AssetRef?
end

-- Inverse kinematics on the entity's Animator each fixed step, after its layers' pose: two-bone limbs put on targets or the ground, the pelvis lowered to the lower foot, and a head and eyes turned toward a point.
declare extern type AnimatorIk with
	-- How the grounded limbs probe the ground and how far the pelvis drops. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Ground: {Pelvis: string, Layers: {string}, ProbeAbove: number, ProbeBelow: number, FootHeight: number, MaxPelvisDrop: number, PelvisSpeed: number, AlignToSlope: number, Weight: number}
	-- At most four two-bone chains (legs, arms), solved in order after the ground placement. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Limbs: {{Root: string, Mid: string, Tip: string, Target: Entity?, Position: vector, Rotation: Quat, Pole: vector, Weight: number, RotationWeight: number, Ground: boolean}}
	-- The head, neck and eyes turned toward a point, solved after the limbs. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	LookAt: {Head: string, Neck: string, LeftEye: string, RightEye: string, Target: Entity?, Position: vector, Forward: vector, Up: vector, MaxYaw: number, MaxPitch: number, EyeMaxAngle: number, NeckShare: number, TurnSpeed: number, Weight: number}
	-- The direction the head looks, a unit vector in the Animator entity's space (zero before its first look); written by the engine only. [All modes; Runtime|Test; pure/read]
	LookDirection: vector
	-- The pelvis's current drop toward the ground, in metres (0 or below); written by the engine only. [All modes; Runtime|Test; pure/read]
	PelvisOffset: number
	-- Set the 1-based limb's goal: an Entity sets its Target with Position zero, a vector clears Target and sets the world Position; Rotation is the given one or the identity. A limb the AnimatorIk lacks, a grounded limb (its goal comes from the ground) or an entity that is not alive raises an error. [All modes; Runtime|Test; mutates]
	SetLimbTarget: (self: AnimatorIk, limb: number, target: Entity | vector, rotation: Quat?) -> ()
	-- Set the 1-based limb's Weight, from 0 (animated) to 1 (on its goal), and its RotationWeight when given. A limb the AnimatorIk lacks or a weight outside [0, 1] raises an error. [All modes; Runtime|Test; mutates]
	SetLimbWeight: (self: AnimatorIk, limb: number, weight: number, rotationWeight: number?) -> ()
	-- Look at an Entity (its Target, Position zero) or a world point (Target cleared), with LookAt.Weight the given one or 1; nil sets the Weight to 0, keeping the target. A weight outside [0, 1] or an entity that is not alive raises an error. [All modes; Runtime|Test; mutates]
	SetLookAt: (self: AnimatorIk, target: (Entity | vector)?, weight: number?) -> ()
end

-- An opaque immutable asset handle; resolve metadata through Assets.
declare extern type AssetRef with
	-- Compares asset handles, so two references to the same asset are equal. [All modes; LoadTime|Runtime|Test; pure/read]
	__eq: (self: AssetRef, other: AssetRef) -> boolean
end

-- Hears the scene from the entity's position and orientation.
declare extern type AudioListener with
	-- Whether this listener is used; with several primaries the first in canonical order wins, without any the primary camera listens. [All modes; Runtime|Test; pure/read; setter mutates]
	Primary: boolean
end

-- The acoustic material of the colliders on its entity, or of a body's colliders when on the body's entity: how much of a sound passing through them is heard, and how muffled.
declare extern type AudioOccluder with
	-- A Custom material's muffling: the low-pass cutoff in Hz of a sound through it; 0 none. [All modes; Runtime|Test; pure/read; setter mutates]
	LowPass: number
	-- The material's preset; Custom uses Transmission and LowPass. [All modes; Runtime|Test; pure/read; setter mutates]
	Material: AudioOccluderMaterial
	-- A Custom material's level through one crossing (0 blocks, 1 lets all through). [All modes; Runtime|Test; pure/read; setter mutates]
	Transmission: number
end

-- Whether its AudioSource is heard through walls, over the project's Audio.Occlusion.Enabled.
declare extern type AudioOcclusion with
	-- Whether the source is occluded by walls and heard through portals: false plays it unoccluded whatever the project says, true occludes it where the project leaves occlusion off. [All modes; Runtime|Test; pure/read; setter mutates]
	Occluded: boolean
end

-- An opening between two AudioRooms on a doorway's or a window's frame (never its moving leaf): sound in one room is heard in the other through it, as open as Openness.
declare extern type AudioPortal with
	-- The opening's half width (X), half height (Y) and half depth (Z, through the wall), in metres; its rooms lie beyond its depth along Z. [All modes; Runtime|Test; pure/read; setter mutates]
	HalfExtents: vector
	-- How open it is, the level it lets through (0 closed, 1 wide open): a door's script writes it as the leaf swings. [All modes; Runtime|Test; pure/read; setter mutates]
	Openness: number
end

-- A space whose reverb the listener hears inside it, blended at its edges.
declare extern type AudioReverbZone with
	-- How far inside its surface the zone's reverb fades in, in metres: fully heard deeper in, not at all outside. [All modes; Runtime|Test; pure/read; setter mutates]
	BlendDistance: number
	-- A Custom zone's damping: how fast its echo loses its highs (0 to 1). [All modes; Runtime|Test; pure/read; setter mutates]
	Damping: number
	-- A box's half sizes along the entity's axes, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	HalfExtents: vector
	-- The reverb the zone stands for; Custom uses RoomSize, Damping, Width and Wet. [All modes; Runtime|Test; pure/read; setter mutates]
	Preset: AudioReverbPreset
	-- The order of overlapping zones, the highest first: a zone the listener is fully inside wins over lower ones. [All modes; Runtime|Test; pure/read; setter mutates]
	Priority: number
	-- A sphere's radius in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	Radius: number
	-- A Custom zone's room size: how long its echo lasts (0 to 1). [All modes; Runtime|Test; pure/read; setter mutates]
	RoomSize: number
	-- The zone's volume. [All modes; Runtime|Test; pure/read; setter mutates]
	Shape: AudioZoneShape
	-- A Custom zone's echo level (0 to 1). [All modes; Runtime|Test; pure/read; setter mutates]
	Wet: number
	-- A Custom zone's stereo width (0 to 1). [All modes; Runtime|Test; pure/read; setter mutates]
	Width: number
end

-- A room of sound through walls: a box a sound in another room reaches only through open AudioPortals (or through the walls).
declare extern type AudioRoom with
	-- The room's half sizes along the entity's axes, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	HalfExtents: vector
	-- Whether the room is open air (a yard, a street): between two outdoor points a sound bends round what stands between them, never quieter than the project's Diffraction. [All modes; Runtime|Test; pure/read; setter mutates]
	Outdoor: boolean
	-- The order of overlapping rooms, the highest first: a cellar under a hall takes the points of both. [All modes; Runtime|Test; pure/read; setter mutates]
	Priority: number
end

-- Plays an audio clip, optionally positioned at the entity.
declare extern type AudioSource with
	-- The distance attenuation model of a spatial sound. [All modes; Runtime|Test; pure/read; setter mutates]
	Attenuation: Attenuation
	-- The audio clip to play; null plays nothing. [All modes; Runtime|Test; pure/read; setter mutates]
	Clip: AssetRef?
	-- The strength of the Doppler pitch shift (0 disables it). [All modes; Runtime|Test; pure/read; setter mutates]
	DopplerFactor: number
	-- The mixer group the sound plays in. [All modes; Runtime|Test; pure/read; setter mutates]
	Group: AudioGroup
	-- Whether this source owns an unpaused voice. [All modes; Runtime|Test; pure/read]
	IsPlaying: (self: AudioSource) -> boolean
	-- Whether the clip restarts when it ends. [All modes; Runtime|Test; pure/read; setter mutates]
	Loop: boolean
	-- The distance beyond which the sound stops getting quieter, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxDistance: number
	-- The distance within which the sound plays at full volume, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	MinDistance: number
	-- Pause this source without losing its cursor. [All modes; Runtime|Test; mutates]
	Pause: (self: AudioSource) -> ()
	-- The playback speed and pitch multiplier (1 is unchanged). [All modes; Runtime|Test; pure/read; setter mutates]
	Pitch: number
	-- Start or restart this active source; offset, in seconds (0 to 3600), starts it that far into its clip (modulo the clip for a looping source; past a once-played clip's end it plays nothing), over its AudioSourceEffects' StartOffset and RandomStartOffset. [All modes; Runtime|Test; mutates]
	Play: (self: AudioSource, offset: number?) -> ()
	-- Whether the clip starts playing when the play session starts. [All modes; Runtime|Test; pure/read; setter mutates]
	PlayOnStart: boolean
	-- Resume this active source's paused voice. [All modes; Runtime|Test; mutates]
	Resume: (self: AudioSource) -> ()
	-- How quickly the attenuation model falls off (1 is the model's own rate). [All modes; Runtime|Test; pure/read; setter mutates]
	Rolloff: number
	-- Whether the sound is positioned at the entity and attenuated with distance. [All modes; Runtime|Test; pure/read; setter mutates]
	Spatial: boolean
	-- Release this source's voice. [All modes; Runtime|Test; mutates]
	Stop: (self: AudioSource) -> ()
	-- The linear volume multiplier (1 is the clip's own level). [All modes; Runtime|Test; pure/read; setter mutates]
	Volume: number
end

-- Filters an AudioSource's voice, scales its reverb send and chooses where in its clip it starts.
declare extern type AudioSourceEffects with
	-- The high-pass filter's cutoff in Hz, which thins the sound below it (a radio); 0 is off. [All modes; Runtime|Test; pure/read; setter mutates]
	HighPass: number
	-- The low-pass filter's cutoff in Hz, which muffles the sound above it (a distant engine, behind a wall); 0 is off. [All modes; Runtime|Test; pure/read; setter mutates]
	LowPass: number
	-- Whether the sound starts at a frame of its clip picked from the entity's id and the clip instead of StartOffset, so copies of one loop never play in phase; the same frame in every session. [All modes; Runtime|Test; pure/read; setter mutates]
	RandomStartOffset: boolean
	-- How much of the sound reaches the listener's reverb, a multiplier of its group's send (0 keeps it dry). [All modes; Runtime|Test; pure/read; setter mutates]
	ReverbSend: number
	-- Where in its clip the sound starts, in seconds (modulo the clip for a loop). [All modes; Runtime|Test; pure/read; setter mutates]
	StartOffset: number
end

-- Optional behaviour lifecycle callbacks in execution order and canonical entity order.
declare extern type Behaviour with
	-- Called in the fixed step for each event an Animator layer's time passes on this entity, after every Animator of the tick was posed, in layer and firing order. [All modes; Runtime|Test; mutates]
	OnAnimationEvent: (self: ScriptInstance, event: AnimationEvent) -> ()
	-- Called when a collision begins, with the other entity and contact. [All modes; Runtime|Test; mutates]
	OnCollisionEnter: (self: ScriptInstance, other: Entity, contact: CollisionContact) -> ()
	-- Called when a 2D collision begins, with the other entity and the contact in the XY plane. [All modes; Runtime|Test; mutates]
	OnCollisionEnter2D: (self: ScriptInstance, other: Entity, contact: CollisionContact) -> ()
	-- Called when the corresponding collision or trigger transition occurs. [All modes; Runtime|Test; mutates]
	OnCollisionExit: (self: ScriptInstance, other: Entity) -> ()
	-- Called when the corresponding 2D collision or trigger transition occurs. [All modes; Runtime|Test; mutates]
	OnCollisionExit2D: (self: ScriptInstance, other: Entity) -> ()
	-- Called once when the instance is created: for a scene's entities when the session or a Scene.Load or Scene.Reload starts the scene, for a spawned entity before Scene.CreateEntity or Scene.Instantiate returns. [All modes; Runtime|Test; mutates]
	OnCreate: (self: ScriptInstance) -> ()
	-- Called at the corresponding lifecycle transition. [All modes; Runtime|Test; mutates]
	OnDestroy: (self: ScriptInstance) -> ()
	-- Called at the corresponding lifecycle transition. [All modes; Runtime|Test; mutates]
	OnDisable: (self: ScriptInstance) -> ()
	-- Called at the corresponding lifecycle transition. [All modes; Runtime|Test; mutates]
	OnEnable: (self: ScriptInstance) -> ()
	-- Called for the current fixed, presentation or late presentation phase. [All modes; Runtime|Test; mutates]
	OnFixedUpdate: (self: ScriptInstance, dt: number) -> ()
	-- Called after the class is replaced while instance state survives. [EditorOnly; Runtime|Test; mutates]
	OnHotReload: (self: ScriptInstance) -> ()
	-- Called in the fixed step when this entity's joint (any of the twelve joint components; a GearJoint or RackAndPinionJoint that slips) breaks, after the physics step's collision and trigger callbacks, with the force (N) and torque (N m) of the last collision step that broke it; Broken is true by then. [All modes; Runtime|Test; mutates]
	OnJointBreak: (self: ScriptInstance, force: number, torque: number) -> ()
	-- Called for the current fixed, presentation or late presentation phase. [All modes; Runtime|Test; mutates]
	OnLateUpdate: (self: ScriptInstance, dt: number) -> ()
	-- Called when Loc.SetLocale changes the session's locale, before that call returns: on every started, enabled behaviour that defines it, the caller's own included, in execution order, whether or not the world is paused (redraw texts here). Loc.SetLocale raises inside it. A new scene's behaviours after Scene.Load or Scene.Reload start in the locale without it. [All modes; Runtime|Test; mutates]
	OnLocaleChanged: (self: ScriptInstance, locale: string, previous: string) -> ()
	-- Called in Play in the fixed step's NavigationAgents phase when a NavPassage's open state or key changes (a script's write, a Box NavObstacle that covers or uncovers a ClosedByObstacles passage), before the crowd moves: on every started, enabled behaviour that defines it, in execution order, each change in the passage table's order; the queries already see the new state (re-plan a path that crosses it here). Never while the world is paused, and not for the state a session starts with. [All modes; Runtime|Test; mutates]
	OnNavPassageChanged: (self: ScriptInstance, passage: Entity, open: boolean) -> ()
	-- Called in the fixed step when this entity's Rope lets go of its connected end above its BreakForce, after the physics step's joint breaks, with the span tension (N) it broke at; Broken is true by then and the cable hangs from its start. [All modes; Runtime|Test; mutates]
	OnRopeBreak: (self: ScriptInstance, tension: number) -> ()
	-- Called once before the instance's first update, in a start flush: for a scene's entities after every OnCreate when the session or a Scene.Load or Scene.Reload starts the scene; for an entity created during the session at the next fixed step's start flush, before that tick's OnFixedUpdate (or in the running start flush, when an OnStart, or an OnCreate run by a start flush or a scene's startup, creates it), never in the frame phase, so it reads the tick's input and fixed delta whatever the frame rate. Its physics bodies exist from then on. While no tick runs (time scale 0) an entity created meanwhile gets no OnStart, and so no OnUpdate, until the first tick after the scale returns. [All modes; Runtime|Test; mutates]
	OnStart: (self: ScriptInstance) -> ()
	-- Called on this SubScene anchor's behaviours in the fixed step whose SubScenes phase placed its island (or at the start, for a start island), after the island's OnStart and with its bodies made, before that tick's OnFixedUpdate, in canonical order of the anchors. [All modes; Runtime|Test; mutates]
	OnSubSceneLoaded: (self: ScriptInstance) -> ()
	-- Called on this SubScene anchor's behaviours in the fixed step whose SubScenes phase destroyed its island, before the island's OnDestroy at that tick's destroy flush, in canonical order of the anchors. [All modes; Runtime|Test; mutates]
	OnSubSceneUnloaded: (self: ScriptInstance) -> ()
	-- Called when the corresponding collision or trigger transition occurs. [All modes; Runtime|Test; mutates]
	OnTriggerEnter: (self: ScriptInstance, other: Entity) -> ()
	-- Called when the corresponding 2D collision or trigger transition occurs. [All modes; Runtime|Test; mutates]
	OnTriggerEnter2D: (self: ScriptInstance, other: Entity) -> ()
	-- Called when the corresponding collision or trigger transition occurs. [All modes; Runtime|Test; mutates]
	OnTriggerExit: (self: ScriptInstance, other: Entity) -> ()
	-- Called when the corresponding 2D collision or trigger transition occurs. [All modes; Runtime|Test; mutates]
	OnTriggerExit2D: (self: ScriptInstance, other: Entity) -> ()
	-- Called when Cancel is pressed, at the focused UI element (or the last canvas when none is focused); bubbles like OnUiClick. [All modes; Runtime|Test; mutates]
	OnUiCancel: (self: ScriptInstance, element: Entity) -> boolean?
	-- Called when a UI button is clicked or submitted, at its entity, then bubbling to its ancestors; return true to stop it. [All modes; Runtime|Test; mutates]
	OnUiClick: (self: ScriptInstance, element: Entity) -> boolean?
	-- Called when a UI element gains (true) or loses (false) keyboard and gamepad focus; bubbles like OnUiClick. [All modes; Runtime|Test; mutates]
	OnUiFocus: (self: ScriptInstance, element: Entity, focused: boolean) -> boolean?
	-- Called when the pointer enters (true) or leaves (false) an interactable UI widget; bubbles like OnUiClick. [All modes; Runtime|Test; mutates]
	OnUiHover: (self: ScriptInstance, element: Entity, hovered: boolean) -> boolean?
	-- Called when interaction scrolls a UI scroll view, with its new ScrollPosition (x, y, 0); bubbles like OnUiClick. [All modes; Runtime|Test; mutates]
	OnUiScroll: (self: ScriptInstance, element: Entity, position: vector) -> boolean?
	-- Called when Enter (or Submit) is pressed while a UI text input has focus, with its text; bubbles like OnUiClick. [All modes; Runtime|Test; mutates]
	OnUiSubmit: (self: ScriptInstance, element: Entity, text: string) -> boolean?
	-- Called when typing or an editing key changes a UI text input's Text, with its new text; bubbles like OnUiClick. [All modes; Runtime|Test; mutates]
	OnUiTextChanged: (self: ScriptInstance, element: Entity, text: string) -> boolean?
	-- Called when interaction changes a UI toggle's IsOn (a boolean) or a UI slider's Value (a number); bubbles like OnUiClick. [All modes; Runtime|Test; mutates]
	OnUiValueChanged: (self: ScriptInstance, element: Entity, value: boolean | number) -> boolean?
	-- Called for the current fixed, presentation or late presentation phase. [All modes; Runtime|Test; mutates]
	OnUpdate: (self: ScriptInstance, dt: number) -> ()
end

-- Places the entity on a joint of the Animator's Skeleton (a bone), the Animator being the nearest one above the entity, each fixed step after the pose is sampled; the entity and its children draw with the skin.
declare extern type BoneAttachment with
	-- The name of a joint of the Animator's Skeleton (a bone), matched exactly as Animator:GetJointTransform matches it; empty attaches to nothing. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Bone: string
	-- The entity's position relative to the joint it attaches to, a joint of the Animator's Skeleton (a bone), in metres along the joint's axes, in the Animator entity's units. [All modes; Runtime|Test; pure/read; setter mutates]
	Offset: vector
	-- The entity's rotation relative to the joint it attaches to, a joint of the Animator's Skeleton (a bone): a unit quaternion. [All modes; Runtime|Test; pure/read; setter mutates]
	Rotation: Quat
end

-- A box-shaped collider in the entity's space.
declare extern type BoxCollider with
	-- Half the box's size along each local axis, in metres; at least 1 mm. [All modes; Runtime|Test; pure/read; setter mutates]
	HalfExtents: vector
	-- Whether the collider only detects overlaps instead of colliding. [All modes; Runtime|Test; pure/read; setter mutates]
	IsTrigger: boolean
	-- The box centre relative to the entity, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	Offset: vector
	-- The box rotation relative to the entity: a unit quaternion. [All modes; Runtime|Test; pure/read; setter mutates]
	Rotation: Quat
end

-- A rectangle collider in the entity's XY plane.
declare extern type BoxCollider2D with
	-- The rectangle's rotation about the entity's Z axis, counter-clockwise, in degrees. [All modes; Runtime|Test; pure/read; setter mutates]
	Angle: number
	-- Half the rectangle's size along local X and Y; at least 1 mm. [All modes; Runtime|Test; pure/read; setter mutates]
	HalfExtents: vector
	-- Whether the collider only detects overlaps instead of colliding. [All modes; Runtime|Test; pure/read; setter mutates]
	IsTrigger: boolean
	-- The rectangle's centre relative to the entity, in its XY plane. [All modes; Runtime|Test; pure/read; setter mutates]
	Offset: vector
end

-- Floats the Dynamic body of the entity's RigidBody on water: each solid collider is submerged against the surface under it, with the water's density and drag.
declare extern type Buoyancy with
	-- The water's drag on the body's turning (Jolt's angular drag coefficient). [All modes; Runtime|Test; pure/read; setter mutates]
	AngularDrag: number
	-- Multiplies the buoyant force: 1 is physical, 0 none. [All modes; Runtime|Test; pure/read; setter mutates]
	BuoyancyScale: number
	-- The water's drag on the body's motion relative to the water (Jolt's linear drag coefficient). [All modes; Runtime|Test; pure/read; setter mutates]
	LinearDrag: number
	-- The entity whose Water floats the body (a Rectangle only within its footprint and volume); null takes, per collider, the water that holds its centre. [All modes; Runtime|Test; pure/read; setter mutates]
	Water: Entity?
end

-- Renders the scene from the entity, looking down its local -Z axis.
declare extern type Camera with
	-- What the camera draws behind the scene. [All modes; Runtime|Test; pure/read; setter mutates]
	Clear: ClearMode
	-- The linear background colour when Clear is Color. [All modes; Runtime|Test; pure/read; setter mutates]
	ClearColor: Color
	-- The far clipping distance, in metres; beyond it nothing is drawn or culled in. [All modes; Runtime|Test; pure/read; setter mutates]
	FarClip: number
	-- The near clipping distance, in metres; below FarClip. [All modes; Runtime|Test; pure/read; setter mutates]
	NearClip: number
	-- Half the visible height of the orthographic projection, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	OrthographicSize: number
	-- Whether this is the scene's primary camera (exactly one active camera should be); a camera with a CameraTarget never renders the game view. [All modes; Runtime|Test; pure/read; setter mutates]
	Primary: boolean
	-- Perspective or orthographic projection. [All modes; Runtime|Test; pure/read; setter mutates]
	Projection: ProjectionType
	-- Ray through a viewport pixel center, origin top-left, using the rendered camera pose; under a PixelPerfectCamera through its snapped reference view and the output mapping. [All modes; Runtime|Test; pure/read]
	ScreenToWorldRay: (self: Camera, x: number, y: number) -> (vector, vector)
	-- Ray through a viewport pixel center, origin top-left, from the camera pose given (a finite position and a rotation, normalized) instead of the rendered one, so gameplay can aim in the fixed step from a pose it keeps there; the camera's projection and the session's view size as ScreenToWorldRay's, under a PixelPerfectCamera through the given position's snapped reference view. [All modes; Runtime|Test; pure/read]
	ScreenToWorldRayFrom: (self: Camera, x: number, y: number, position: vector, rotation: Quat) -> (vector, vector)
	-- The vertical field of view of the perspective projection, in degrees. [All modes; Runtime|Test; pure/read; setter mutates]
	VerticalFov: number
	-- Project to top-left pixel coordinates and reverse-Z depth using the rendered camera pose; under a PixelPerfectCamera through its snapped reference view and the output mapping. [All modes; Runtime|Test; pure/read]
	WorldToScreen: (self: Camera, point: vector) -> vector
end

-- The render layers the entity's camera draws; a camera without one draws every layer.
declare extern type CameraLayers with
	-- Names of the project's RenderLayers the camera draws, at most 32; an undeclared name adds none (RENDER_LAYER_UNKNOWN), so an empty list, or one of undeclared names, draws nothing. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Layers: {string}
end

-- The entity's camera lens: depth of field and a vignette, drawn in the views its camera renders.
declare extern type CameraLens with
	-- Whether what lies nearer or farther than FocusDistance is blurred (a perspective camera only, RENDER_CAMERA_LENS_IGNORED). [All modes; Runtime|Test; pure/read; setter mutates]
	DepthOfField: boolean
	-- The aperture's f-number: a smaller one blurs more, as a real lens's does at the camera's field of view. [All modes; Runtime|Test; pure/read; setter mutates]
	FStop: number
	-- The distance in sharp focus, in metres; set it from a raycast in OnFixedUpdate to focus on what the camera looks at. [All modes; Runtime|Test; pure/read; setter mutates]
	FocusDistance: number
	-- The largest blur radius, in pixels of a 1080-pixel-high image (scaled with the view). [All modes; Runtime|Test; pure/read; setter mutates]
	MaxBlur: number
	-- How many taps the blur gathers. [All modes; Runtime|Test; pure/read; setter mutates]
	Quality: DepthOfFieldQuality
	-- How much the corners darken, from 0 (no vignette) to 1 (black). [All modes; Runtime|Test; pure/read; setter mutates]
	VignetteIntensity: number
	-- How far from the corners the darkening starts, as a share of the centre-to-corner distance. [All modes; Runtime|Test; pure/read; setter mutates]
	VignetteSmoothness: number
end

-- Renders the entity's camera into a texture view that UI raw images show, instead of the game view.
declare extern type CameraTarget with
	-- The texture view's height in pixels. [All modes; Runtime|Test; pure/read; setter mutates]
	Height: number
	-- How the texture view is post-processed: Simple (cheap) or Full (its own TAA, exposure and shadows). [All modes; Runtime|Test; pure/read; setter mutates]
	Path: CameraTargetPath
	-- Renders on every Nth render of the view that shows it (4 at 60 frames a second is 15 a second); between renders its raw images show its last image. [All modes; Runtime|Test; pure/read; setter mutates]
	UpdateInterval: number
	-- The texture view's width in pixels. [All modes; Runtime|Test; pure/read; setter mutates]
	Width: number
end

-- A capsule-shaped collider along the local Y axis.
declare extern type CapsuleCollider with
	-- Half the height of the cylinder between the hemispheres, in metres; at least 1 mm. [All modes; Runtime|Test; pure/read; setter mutates]
	HalfHeight: number
	-- Whether the collider only detects overlaps instead of colliding. [All modes; Runtime|Test; pure/read; setter mutates]
	IsTrigger: boolean
	-- The capsule centre relative to the entity, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	Offset: vector
	-- The radius of the capsule's hemispheres and cylinder, in metres; at least 1 mm. [All modes; Runtime|Test; pure/read; setter mutates]
	Radius: number
	-- The capsule rotation relative to the entity: a unit quaternion. [All modes; Runtime|Test; pure/read; setter mutates]
	Rotation: Quat
end

-- Moves the entity as a walking character that climbs steps and slopes and collides with the world.
declare extern type CharacterController with
	-- The collider entity the last update stood on (another character's entity when it stood on one), or nil while not grounded or when that entity is disabled or destroyed; Physics.GetSurface reads its friction and surface velocity. [All modes; Runtime|Test; pure/read]
	GetGroundCollider: (self: CharacterController) -> Entity?
	-- Ground normal from the last update; straight up until a controller added this tick has its character, at the next physics step. [All modes; Runtime|Test; pure/read]
	GetGroundNormal: (self: CharacterController) -> vector
	-- The surface the last update stood on, as Physics.GetSurface(self:GetGroundCollider()) reads it, and on a terrain whose layers name surfaces the layer of the cell underfoot (its Layer and Name: a footstep's sound); nil while not grounded or when the ground is disabled or destroyed. [All modes; Runtime|Test; pure/read]
	GetGroundSurface: (self: CharacterController) -> SurfaceInfo?
	-- The entity whose body the character rode in its last physics step, or nil when it rode none or that entity is disabled or destroyed. [All modes; Runtime|Test; pure/read]
	GetRideBody: (self: CharacterController) -> Entity?
	-- The owner of the body that squeezed the character in its last update (the one with the lowest body handle when several did, a deterministic choice), or nil while it is not squeezed or that entity is disabled or destroyed. [All modes; Runtime|Test; pure/read]
	GetSqueezingBody: (self: CharacterController) -> Entity?
	-- The velocity the last update asked for (its step velocity), not the distance it covered; off the ground, without its part into a steep face the character touches, which the update drops. [All modes; Runtime|Test; pure/read]
	GetVelocity: (self: CharacterController) -> vector
	-- The multiplier of the project's gravity for the character. [All modes; Runtime|Test; pure/read; setter mutates]
	GravityFactor: number
	-- The character's total height, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	Height: number
	-- While grounded, the character also moves with the horizontal velocity of what it stands on, so a moving platform carries it; a Dynamic platform lighter than the character never does. A ColliderSurface's SurfaceVelocity carries it either way. [All modes; Runtime|Test; pure/read; setter mutates]
	InheritGroundVelocity: boolean
	-- Whether the last character update found supporting ground; false (in the air) until a controller added this tick has its character, at the next physics step. [All modes; Runtime|Test; pure/read]
	IsGrounded: (self: CharacterController) -> boolean
	-- Whether the last character update found the character squeezed: a Kinematic body, or a Dynamic one not lighter than it, pushing it while something else holds it (a press onto the floor, a piston against a wall). Read in the next fixed update; the engine makes no escape and deals no damage. [All modes; Runtime|Test; pure/read]
	IsSqueezed: (self: CharacterController) -> boolean
	-- Physics layer name from project settings. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Layer: string
	-- The character's mass in kilograms, used when it pushes bodies; a Dynamic body lighter than it supports the character where it stands on it, and never pushes, launches or carries it. The character pushes such a body aside rather than climb it, unless joints hold the body to the world or to a body that is not Dynamic: then it walks up and steps onto it as onto any ground. [All modes; Runtime|Test; pure/read; setter mutates]
	Mass: number
	-- The steepest slope the character can walk up, in degrees. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxSlopeAngle: number
	-- Supply desired velocity for the next fixed character update; a controller added this tick takes it in its character's first update, at the next physics step. [All modes; Runtime|Test; mutates]
	Move: (self: CharacterController, velocity: vector) -> ()
	-- Supply the velocity of the next fixed character update as a free move: in the air the character takes it whole, its vertical part included, with no gravity and no floor sticking (swimming, climbing, gliding); grounded as the update begins (on walkable ground and not leaving it faster than 0.1 m/s) it is Move. Call it every OnFixedUpdate; the last Move or MoveFree of a tick wins. [All modes; Runtime|Test; mutates]
	MoveFree: (self: CharacterController, velocity: vector) -> ()
	-- The radius of the character's capsule, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	Radius: number
	-- While grounded on a Kinematic body, a Dynamic body at least as heavy as the character, or a lighter one that joints or the water hold, the character rides it: each physics step moves and turns it with the body, and after a jump or a step off it keeps the body's velocity until it lands. InheritGroundVelocity adds nothing while it rides. [All modes; Runtime|Test; pure/read; setter mutates]
	RideGround: boolean
	-- The highest step the character climbs without jumping, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	StepHeight: number
end

-- A circle collider in the entity's XY plane.
declare extern type CircleCollider2D with
	-- Whether the collider only detects overlaps instead of colliding. [All modes; Runtime|Test; pure/read; setter mutates]
	IsTrigger: boolean
	-- The circle's centre relative to the entity, in its XY plane. [All modes; Runtime|Test; pure/read; setter mutates]
	Offset: vector
	-- The circle's radius; at least 1 mm. [All modes; Runtime|Test; pure/read; setter mutates]
	Radius: number
end

-- The surface of the solid colliders on this entity: their own friction and restitution, and a velocity that carries what touches them (a conveyor belt).
declare extern type ColliderSurface with
	-- The friction coefficient of contacts with this entity's colliders, used instead of their body's; a contact uses the geometric mean of its two sides' values (0.02 is polished ice). [All modes; Runtime|Test; pure/read; setter mutates]
	Friction: number
	-- The bounciness of contacts with this entity's colliders, used instead of their body's, from no bounce (0) to elastic (1); a contact uses the larger of its two sides' values. [All modes; Runtime|Test; pure/read; setter mutates]
	Restitution: number
	-- The velocity this entity's colliders' surface moves at while the body stays still, in metres per second along the entity's own axes (its rotation, never its scale): a body resting on it is carried by friction, and a grounded character whatever its InheritGroundVelocity, each by its part along the surface alone (a part off the surface lifts and presses nothing). A write takes effect at the next physics step without rebuilding the body, so a belt can stop, reverse or speed up at any tick. [All modes; Runtime|Test; pure/read; setter mutates]
	SurfaceVelocity: vector
end

-- A local linear RGBA float value. Channels are finite and unclamped, allowing HDR values.
declare extern type Color with
	-- Compares the four channels exactly, like vector equality. [All modes; LoadTime|Runtime|Test; pure/read]
	__eq: (self: Color, other: Color) -> boolean
	-- The local alpha channel, finite and unclamped. [All modes; LoadTime|Runtime|Test; pure/read; local setter]
	a: number
	-- The local linear blue channel, finite and unclamped. [All modes; LoadTime|Runtime|Test; pure/read; local setter]
	b: number
	-- The local linear green channel, finite and unclamped. [All modes; LoadTime|Runtime|Test; pure/read; local setter]
	g: number
	-- The local linear red channel, finite and unclamped. [All modes; LoadTime|Runtime|Test; pure/read; local setter]
	r: number
end

declare Color: {
	-- Reads #RRGGBB or #RRGGBBAA, case-insensitively, as linear channel bytes divided by 255; absent alpha is one. [All modes; LoadTime|Runtime|Test; pure/read]
	FromHex: (hex: string) -> Color,
	-- Interpolates all four linear channels with t clamped to [0, 1], producing a new color. [All modes; LoadTime|Runtime|Test; pure/read]
	Lerp: (a: Color, b: Color, t: number) -> Color,
	-- Creates a linear color; alpha defaults to one. Channels must fit finite engine floats. [All modes; LoadTime|Runtime|Test; pure/read]
	New: (r: number, g: number, b: number, a: number?) -> Color,
}

-- A ball and socket whose axis stays within a cone of where the other body holds it, twisting freely, like a pendulum in a cone or a lamp on a chain.
declare extern type ConeJoint with
	-- The ball's centre in this entity's space, in metres (its scale applies). [All modes; Runtime|Test; pure/read; setter mutates]
	Anchor: vector
	-- The cone's axis in this entity's space. Normalized when used; a zero axis makes the joint invalid. [All modes; Runtime|Test; pure/read; setter mutates]
	Axis: vector
	-- The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakForce: number
	-- The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakTorque: number
	-- Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made. [All modes; Runtime|Test; pure/read; setter mutates]
	Broken: boolean
	-- Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideConnected: boolean
	-- The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedBody: Entity?
	-- The angle in degrees between the joint's Axis and where the other body holds it, after the last physics step (at most HalfConeAngle, up to the solver's correction). [All modes; Runtime|Test; pure/read]
	GetAngle: (self: ConeJoint) -> number
	-- The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce. [All modes; Runtime|Test; pure/read]
	GetForce: (self: ConeJoint) -> number
	-- The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque. [All modes; Runtime|Test; pure/read]
	GetTorque: (self: ConeJoint) -> number
	-- The most the axis swings from where the other body holds it, in degrees. [All modes; Runtime|Test; pure/read; setter mutates]
	HalfConeAngle: number
	-- The joint's solver position steps: 0 is the world's 2; more corrects its drift harder. [All modes; Runtime|Test; pure/read; setter mutates]
	PositionSteps: number
	-- The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints'). [All modes; Runtime|Test; pure/read; setter mutates]
	VelocitySteps: number
end

-- Projects a Material onto the meshes and terrains inside a box below the entity (along its -Y), fading by angle and distance; receivers tagged NoDecals, and their children, take none. Presentation only.
declare extern type Decal with
	-- Whether the decal blends its material's base colour into the surface's. [All modes; Runtime|Test; pure/read; setter mutates]
	AffectBaseColor: boolean
	-- Whether the decal adds its material's emission to the surface. [All modes; Runtime|Test; pure/read; setter mutates]
	AffectEmissive: boolean
	-- Whether the decal blends its material's normal map into the surface's normal. [All modes; Runtime|Test; pure/read; setter mutates]
	AffectNormal: boolean
	-- Whether the decal blends its material's roughness and metallic into the surface's. [All modes; Runtime|Test; pure/read; setter mutates]
	AffectRoughness: boolean
	-- The angle at and past which the decal is gone, in degrees. [All modes; Runtime|Test; pure/read; setter mutates]
	AngleFadeEnd: number
	-- The angle between a surface's normal and the projection's reverse (the entity's +Y) at which the decal starts to fade, in degrees; at most AngleFadeEnd. [All modes; Runtime|Test; pure/read; setter mutates]
	AngleFadeStart: number
	-- The camera distance at and past which the decal is gone, in metres; 0 with Start 0: no distance fade. [All modes; Runtime|Test; pure/read; setter mutates]
	FadeDistanceEnd: number
	-- The camera distance at which the decal starts to fade, in metres; at most FadeDistanceEnd (both 0: no distance fade). [All modes; Runtime|Test; pure/read; setter mutates]
	FadeDistanceStart: number
	-- The material projected: its base colour and alpha, normal, roughness, metallic and emission, with its factors and UV transform; a Mask material cuts at its AlphaCutoff. Null draws nothing. [All modes; Runtime|Test; pure/read; setter mutates]
	Material: AssetRef?
	-- Multiplies the material's alpha. [All modes; Runtime|Test; pure/read; setter mutates]
	Opacity: number
	-- The box in metres before the entity's scale: X and Z across the surface, Y the projection depth along the entity's -Y. [All modes; Runtime|Test; pure/read; setter mutates]
	Size: vector
	-- The order overlapping decals blend in: higher blends later (on top); ties by entity, then placement. [All modes; Runtime|Test; pure/read; setter mutates]
	SortOrder: number
end

-- A ring of decals of one Material that scripts place at run time (DecalSet:Place) for tracks and footprints: past Capacity the oldest is recycled, each fades in and out by its age on the world's clock. Presentation only: the placements are never saved or hashed.
declare extern type DecalSet with
	-- Whether the decal blends its material's base colour into the surface's. [All modes; Runtime|Test; pure/read; setter mutates]
	AffectBaseColor: boolean
	-- Whether the decal adds its material's emission to the surface. [All modes; Runtime|Test; pure/read; setter mutates]
	AffectEmissive: boolean
	-- Whether the decal blends its material's normal map into the surface's normal. [All modes; Runtime|Test; pure/read; setter mutates]
	AffectNormal: boolean
	-- Whether the decal blends its material's roughness and metallic into the surface's. [All modes; Runtime|Test; pure/read; setter mutates]
	AffectRoughness: boolean
	-- The angle at and past which the decal is gone, in degrees. [All modes; Runtime|Test; pure/read; setter mutates]
	AngleFadeEnd: number
	-- The angle between a surface's normal and the projection's reverse (the entity's +Y) at which the decal starts to fade, in degrees; at most AngleFadeEnd. [All modes; Runtime|Test; pure/read; setter mutates]
	AngleFadeStart: number
	-- The most placements held; a placement past it recycles the oldest. [All modes; Runtime|Test; pure/read; setter mutates]
	Capacity: number
	-- Remove every placement of the set; serials go on from the last. [All modes; Runtime|Test; mutates]
	Clear: (self: DecalSet) -> ()
	-- The camera distance at and past which the decal is gone, in metres; 0 with Start 0: no distance fade. [All modes; Runtime|Test; pure/read; setter mutates]
	FadeDistanceEnd: number
	-- The camera distance at which the decal starts to fade, in metres; at most FadeDistanceEnd (both 0: no distance fade). [All modes; Runtime|Test; pure/read; setter mutates]
	FadeDistanceStart: number
	-- How long a new placement takes to fade in, in seconds. [All modes; Runtime|Test; pure/read; setter mutates]
	FadeInTime: number
	-- How long a placement fades out before its Lifetime ends, in seconds. [All modes; Runtime|Test; pure/read; setter mutates]
	FadeOutTime: number
	-- Read the placements alive at the world's time (Time.GetTime): those placed and not yet past the set's Lifetime, at most Capacity. [All modes; Runtime|Test; pure/read]
	GetCount: (self: DecalSet) -> number
	-- How long a placement lives on the world's clock, in seconds; 0 keeps it until recycled or cleared. [All modes; Runtime|Test; pure/read; setter mutates]
	Lifetime: number
	-- The material every placement projects, as a Decal's. Null draws nothing. [All modes; Runtime|Test; pure/read; setter mutates]
	Material: AssetRef?
	-- Multiplies every placement's opacity. [All modes; Runtime|Test; pure/read; setter mutates]
	Opacity: number
	-- Place a decal of the set at a world position, turned by rotation (none by default) so the box projects down its -Y, size metres across X and Z and deep along Y (the set's Size by default, each from 0.01 to 1000) and of opacity 0 to 1 (1 by default), at the world's time; returns its serial, counting from 1. Past Capacity it recycles the oldest. A non-finite input or a value outside its range raises an error. Decals are presentation, so the simulated state does not change; in a play session only. [All modes; Runtime|Test; mutates]
	Place: (self: DecalSet, position: vector, rotation: Quat?, size: vector?, opacity: number?) -> number
	-- The oldest share of a full ring that fades out by rank, so the placement the next one recycles is already invisible; 0 fades none. [All modes; Runtime|Test; pure/read; setter mutates]
	RecycleFade: number
	-- The box of a placement that names none, in metres: X and Z across the surface, Y the projection depth. [All modes; Runtime|Test; pure/read; setter mutates]
	Size: vector
	-- The order overlapping decals blend in: higher blends later (on top); ties by entity, then placement. [All modes; Runtime|Test; pure/read; setter mutates]
	SortOrder: number
end

-- A sun-like light shining down the entity's local -Z axis.
declare extern type DirectionalLight with
	-- The number of shadow cascades, from 1 to 4. [All modes; Runtime|Test; pure/read; setter mutates]
	CascadeCount: number
	-- The cascade split blend from uniform (0) to logarithmic (1). [All modes; Runtime|Test; pure/read; setter mutates]
	CascadeSplitLambda: number
	-- Whether the light casts cascaded soft shadows. [All modes; Runtime|Test; pure/read; setter mutates]
	CastShadows: boolean
	-- The linear light colour. [All modes; Runtime|Test; pure/read; setter mutates]
	Color: Color
	-- The shadow depth bias, in shadow-map texels. [All modes; Runtime|Test; pure/read; setter mutates]
	DepthBias: number
	-- The unitless brightness multiplied with Color. [All modes; Runtime|Test; pure/read; setter mutates]
	Intensity: number
	-- The angular diameter of the light source, in degrees; larger values soften shadow penumbrae. [All modes; Runtime|Test; pure/read; setter mutates]
	LightAngle: number
	-- The shadow normal-offset bias, in shadow-map texels. [All modes; Runtime|Test; pure/read; setter mutates]
	NormalBias: number
	-- How far from the camera shadows reach, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	ShadowDistance: number
end

-- Keeps a point of the body of the RigidBody at or above the entity between a minimum and a maximum distance from a point of another body or of the world, like a rope, a chain link or a rod, with an optional spring and breaking.
declare extern type DistanceJoint with
	-- The joint's point in this entity's space, in metres (its scale applies). [All modes; Runtime|Test; pure/read; setter mutates]
	Anchor: vector
	-- The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakForce: number
	-- Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made. [All modes; Runtime|Test; pure/read; setter mutates]
	Broken: boolean
	-- Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideConnected: boolean
	-- The other end's point in ConnectedBody's space, in metres (its scale applies); in world space when ConnectedBody is null. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedAnchor: vector
	-- The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedBody: Entity?
	-- The damping ratio of the limits' spring: 0 oscillates, 1 is critically damped. [All modes; Runtime|Test; pure/read; setter mutates]
	Damping: number
	-- The frequency of the spring that softens the limits, in hertz: 0 is rigid, low values stretch like an elastic rope. [All modes; Runtime|Test; pure/read; setter mutates]
	Frequency: number
	-- The distance in metres between the joint's two anchors after the last physics step. [All modes; Runtime|Test; pure/read]
	GetDistance: (self: DistanceJoint) -> number
	-- The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce. [All modes; Runtime|Test; pure/read]
	GetForce: (self: DistanceJoint) -> number
	-- The longest the distance between the anchors gets, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxDistance: number
	-- The shortest the distance between the anchors gets, in metres; above MaxDistance the joint is invalid. [All modes; Runtime|Test; pure/read; setter mutates]
	MinDistance: number
	-- The joint's solver position steps: 0 is the world's 2; more corrects its drift harder. [All modes; Runtime|Test; pure/read; setter mutates]
	PositionSteps: number
	-- The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints'). [All modes; Runtime|Test; pure/read; setter mutates]
	VelocitySteps: number
end

-- A UUID and scene generation identifying an entity; no native address is exposed. After a Destroy, the entity's reads keep working until the destruction flush, while IsValid is false and its writes raise.
declare extern type Entity with
	-- Validate and add a component and return its proxy; Script instances are synchronized before returning, and nil is returned when the new Script's OnCreate destroyed the entity. Each value holds at most 4096 bytes of text (strings, map keys and Variant text together). [All modes; Runtime|Test; mutates]
	AddComponent: (self: Entity, name: string, values: {[string]: any}?) -> any
	-- Add a nonempty tag of at most 256 bytes if absent; an entity carries at most 256 tags. [All modes; Runtime|Test; mutates]
	AddTag: (self: Entity, tag: string) -> ()
	-- The entity's Animator component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Animator: Animator?
	-- The entity's AnimatorIk component, or nil when absent. [All modes; Runtime|Test; pure/read]
	AnimatorIk: AnimatorIk?
	-- The entity's AudioListener component, or nil when absent. [All modes; Runtime|Test; pure/read]
	AudioListener: AudioListener?
	-- The entity's AudioOccluder component, or nil when absent. [All modes; Runtime|Test; pure/read]
	AudioOccluder: AudioOccluder?
	-- The entity's AudioOcclusion component, or nil when absent. [All modes; Runtime|Test; pure/read]
	AudioOcclusion: AudioOcclusion?
	-- The entity's AudioPortal component, or nil when absent. [All modes; Runtime|Test; pure/read]
	AudioPortal: AudioPortal?
	-- The entity's AudioReverbZone component, or nil when absent. [All modes; Runtime|Test; pure/read]
	AudioReverbZone: AudioReverbZone?
	-- The entity's AudioRoom component, or nil when absent. [All modes; Runtime|Test; pure/read]
	AudioRoom: AudioRoom?
	-- The entity's AudioSource component, or nil when absent. [All modes; Runtime|Test; pure/read]
	AudioSource: AudioSource?
	-- The entity's AudioSourceEffects component, or nil when absent. [All modes; Runtime|Test; pure/read]
	AudioSourceEffects: AudioSourceEffects?
	-- The entity's BoneAttachment component, or nil when absent. [All modes; Runtime|Test; pure/read]
	BoneAttachment: BoneAttachment?
	-- The entity's BoxCollider component, or nil when absent. [All modes; Runtime|Test; pure/read]
	BoxCollider: BoxCollider?
	-- The entity's BoxCollider2D component, or nil when absent. [All modes; Runtime|Test; pure/read]
	BoxCollider2D: BoxCollider2D?
	-- The entity's Buoyancy component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Buoyancy: Buoyancy?
	-- The entity's Camera component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Camera: Camera?
	-- The entity's CameraLayers component, or nil when absent. [All modes; Runtime|Test; pure/read]
	CameraLayers: CameraLayers?
	-- The entity's CameraLens component, or nil when absent. [All modes; Runtime|Test; pure/read]
	CameraLens: CameraLens?
	-- The entity's CameraTarget component, or nil when absent. [All modes; Runtime|Test; pure/read]
	CameraTarget: CameraTarget?
	-- The entity's CapsuleCollider component, or nil when absent. [All modes; Runtime|Test; pure/read]
	CapsuleCollider: CapsuleCollider?
	-- The entity's CharacterController component, or nil when absent. [All modes; Runtime|Test; pure/read]
	CharacterController: CharacterController?
	-- The entity's CircleCollider2D component, or nil when absent. [All modes; Runtime|Test; pure/read]
	CircleCollider2D: CircleCollider2D?
	-- The entity's ColliderSurface component, or nil when absent. [All modes; Runtime|Test; pure/read]
	ColliderSurface: ColliderSurface?
	-- The entity's ConeJoint component, or nil when absent. [All modes; Runtime|Test; pure/read]
	ConeJoint: ConeJoint?
	-- The entity's Decal component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Decal: Decal?
	-- The entity's DecalSet component, or nil when absent. [All modes; Runtime|Test; pure/read]
	DecalSet: DecalSet?
	-- Mark this subtree for the normal destruction flush. [All modes; Runtime|Test; mutates]
	Destroy: (self: Entity) -> ()
	-- The entity's DirectionalLight component, or nil when absent. [All modes; Runtime|Test; pure/read]
	DirectionalLight: DirectionalLight?
	-- The entity's DistanceJoint component, or nil when absent. [All modes; Runtime|Test; pure/read]
	DistanceJoint: DistanceJoint?
	-- The entity's Environment component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Environment: Environment?
	-- Find the first exact child name in depth-first sibling order; recursive defaults false. [All modes; Runtime|Test; pure/read]
	FindChild: (self: Entity, name: string, recursive: boolean?) -> Entity?
	-- The entity's FixedJoint component, or nil when absent. [All modes; Runtime|Test; pure/read]
	FixedJoint: FixedJoint?
	-- The entity's Fog component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Fog: Fog?
	-- The entity's Foliage component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Foliage: Foliage?
	-- The entity's GearJoint component, or nil when absent. [All modes; Runtime|Test; pure/read]
	GearJoint: GearJoint?
	-- Copy the children in sibling order. [All modes; Runtime|Test; pure/read]
	GetChildren: (self: Entity) -> {Entity}
	-- Get a component proxy, or nil when absent. [All modes; Runtime|Test; pure/read]
	function GetComponent(self, name: "Transform"): Transform?
	function GetComponent(self, name: "Static"): Static?
	function GetComponent(self, name: "SubScene"): SubScene?
	function GetComponent(self, name: "MeshRenderer"): MeshRenderer?
	function GetComponent(self, name: "Camera"): Camera?
	function GetComponent(self, name: "CameraTarget"): CameraTarget?
	function GetComponent(self, name: "CameraLayers"): CameraLayers?
	function GetComponent(self, name: "CameraLens"): CameraLens?
	function GetComponent(self, name: "RenderLayer"): RenderLayer?
	function GetComponent(self, name: "DirectionalLight"): DirectionalLight?
	function GetComponent(self, name: "PointLight"): PointLight?
	function GetComponent(self, name: "SpotLight"): SpotLight?
	function GetComponent(self, name: "Environment"): Environment?
	function GetComponent(self, name: "Sky"): Sky?
	function GetComponent(self, name: "PostProcess"): PostProcess?
	function GetComponent(self, name: "Text"): Text?
	function GetComponent(self, name: "RigidBody"): RigidBody?
	function GetComponent(self, name: "BoxCollider"): BoxCollider?
	function GetComponent(self, name: "SphereCollider"): SphereCollider?
	function GetComponent(self, name: "CapsuleCollider"): CapsuleCollider?
	function GetComponent(self, name: "MeshCollider"): MeshCollider?
	function GetComponent(self, name: "CharacterController"): CharacterController?
	function GetComponent(self, name: "ColliderSurface"): ColliderSurface?
	function GetComponent(self, name: "MassProperties"): MassProperties?
	function GetComponent(self, name: "AudioSource"): AudioSource?
	function GetComponent(self, name: "AudioListener"): AudioListener?
	function GetComponent(self, name: "AudioSourceEffects"): AudioSourceEffects?
	function GetComponent(self, name: "AudioReverbZone"): AudioReverbZone?
	function GetComponent(self, name: "AudioOccluder"): AudioOccluder?
	function GetComponent(self, name: "AudioRoom"): AudioRoom?
	function GetComponent(self, name: "AudioPortal"): AudioPortal?
	function GetComponent(self, name: "AudioOcclusion"): AudioOcclusion?
	function GetComponent(self, name: "Script"): Script?
	function GetComponent(self, name: "SpriteRenderer"): SpriteRenderer?
	function GetComponent(self, name: "SpriteAnimator"): SpriteAnimator?
	function GetComponent(self, name: "PixelPerfectCamera"): PixelPerfectCamera?
	function GetComponent(self, name: "Light2D"): Light2D?
	function GetComponent(self, name: "TilemapRenderer"): TilemapRenderer?
	function GetComponent(self, name: "RigidBody2D"): RigidBody2D?
	function GetComponent(self, name: "BoxCollider2D"): BoxCollider2D?
	function GetComponent(self, name: "CircleCollider2D"): CircleCollider2D?
	function GetComponent(self, name: "PolygonCollider2D"): PolygonCollider2D?
	function GetComponent(self, name: "TilemapCollider"): TilemapCollider?
	function GetComponent(self, name: "UiCanvas"): UiCanvas?
	function GetComponent(self, name: "UiRect"): UiRect?
	function GetComponent(self, name: "UiRotation"): UiRotation?
	function GetComponent(self, name: "UiMask"): UiMask?
	function GetComponent(self, name: "UiImage"): UiImage?
	function GetComponent(self, name: "UiRawImage"): UiRawImage?
	function GetComponent(self, name: "UiText"): UiText?
	function GetComponent(self, name: "UiLayout"): UiLayout?
	function GetComponent(self, name: "UiLayoutElement"): UiLayoutElement?
	function GetComponent(self, name: "UiButton"): UiButton?
	function GetComponent(self, name: "UiToggle"): UiToggle?
	function GetComponent(self, name: "UiSlider"): UiSlider?
	function GetComponent(self, name: "UiScrollView"): UiScrollView?
	function GetComponent(self, name: "UiTextInput"): UiTextInput?
	function GetComponent(self, name: "Animator"): Animator?
	function GetComponent(self, name: "SkinnedMesh"): SkinnedMesh?
	function GetComponent(self, name: "BoneAttachment"): BoneAttachment?
	function GetComponent(self, name: "AnimatorIk"): AnimatorIk?
	function GetComponent(self, name: "ParticleEmitter"): ParticleEmitter?
	function GetComponent(self, name: "ParticleLook"): ParticleLook?
	function GetComponent(self, name: "Trail"): Trail?
	function GetComponent(self, name: "ParticleWorld"): ParticleWorld?
	function GetComponent(self, name: "IrradianceVolume"): IrradianceVolume?
	function GetComponent(self, name: "ReflectionProbe"): ReflectionProbe?
	function GetComponent(self, name: "PlanarReflection"): PlanarReflection?
	function GetComponent(self, name: "Terrain"): Terrain?
	function GetComponent(self, name: "TerrainCollider"): TerrainCollider?
	function GetComponent(self, name: "Foliage"): Foliage?
	function GetComponent(self, name: "MaterialParameters"): MaterialParameters?
	function GetComponent(self, name: "Fog"): Fog?
	function GetComponent(self, name: "VolumetricFog"): VolumetricFog?
	function GetComponent(self, name: "NavAgent"): NavAgent?
	function GetComponent(self, name: "NavObstacle"): NavObstacle?
	function GetComponent(self, name: "NavPassage"): NavPassage?
	function GetComponent(self, name: "NavAccess"): NavAccess?
	function GetComponent(self, name: "HingeJoint"): HingeJoint?
	function GetComponent(self, name: "SliderJoint"): SliderJoint?
	function GetComponent(self, name: "DistanceJoint"): DistanceJoint?
	function GetComponent(self, name: "FixedJoint"): FixedJoint?
	function GetComponent(self, name: "PointJoint"): PointJoint?
	function GetComponent(self, name: "SwingTwistJoint"): SwingTwistJoint?
	function GetComponent(self, name: "ConeJoint"): ConeJoint?
	function GetComponent(self, name: "SixDofJoint"): SixDofJoint?
	function GetComponent(self, name: "PathJoint"): PathJoint?
	function GetComponent(self, name: "PulleyJoint"): PulleyJoint?
	function GetComponent(self, name: "GearJoint"): GearJoint?
	function GetComponent(self, name: "RackAndPinionJoint"): RackAndPinionJoint?
	function GetComponent(self, name: "WheeledVehicle"): WheeledVehicle?
	function GetComponent(self, name: "VehicleWheel"): VehicleWheel?
	function GetComponent(self, name: "RenderDistance"): RenderDistance?
	function GetComponent(self, name: "Wind"): Wind?
	function GetComponent(self, name: "Water"): Water?
	function GetComponent(self, name: "Buoyancy"): Buoyancy?
	function GetComponent(self, name: "Decal"): Decal?
	function GetComponent(self, name: "DecalSet"): DecalSet?
	function GetComponent(self, name: "Weather"): Weather?
	function GetComponent(self, name: "Rope"): Rope?
	function GetComponent(self, name: "RopeRenderer"): RopeRenderer?
	-- Returns the entity's fingerprint, or its subtree's with Subtree, as 16 lowercase hex digits: a 64-bit value of its simulated state (its members, the components the options keep, field by field, and its physics state as Body says), without the tick, the world's other state or its own id, so equal state gives an equal value at any tick, in every configuration. Script tables are in no fingerprint. Reads a play session only: an edit evaluation raises, as do an unknown component name, a list over the limit and a non-finite value; an entity pending destruction is read until the flush, with its subtree. [All modes; Runtime|Test; pure/read]
	GetFingerprint: (self: Entity, options: FingerprintOptions?) -> string
	-- Get the parent, or nil for a root. [All modes; Runtime|Test; pure/read]
	GetParent: (self: Entity) -> Entity?
	-- Get the instance of the first script slot whose behaviour has this name, or of the first slot without a name; nil when there is none. [All modes; Runtime|Test; pure/read]
	GetScript: (self: Entity, name: string?) -> any
	-- Get the live instances of the entity's script slots, in slot order. [All modes; Runtime|Test; pure/read]
	GetScripts: (self: Entity) -> {any}
	-- Copy tags in insertion order. [All modes; Runtime|Test; pure/read]
	GetTags: (self: Entity) -> {string}
	-- Get the world AABB of what this entity draws: its render mesh, its sprite's quad and its tilemap's drawn tiles; nil without any of them. [All modes; Runtime|Test; pure/read]
	GetWorldBounds: (self: Entity) -> (vector?, vector?)
	-- Check an exposed component by its exact registry name. [All modes; Runtime|Test; pure/read]
	HasComponent: (self: Entity, name: string) -> boolean
	-- Check an exact tag. [All modes; Runtime|Test; pure/read]
	HasTag: (self: Entity, tag: string) -> boolean
	-- The entity's HingeJoint component, or nil when absent. [All modes; Runtime|Test; pure/read]
	HingeJoint: HingeJoint?
	-- The immutable 16-digit hexadecimal UUID. [All modes; Runtime|Test; pure/read]
	ID: string
	-- The entity's IrradianceVolume component, or nil when absent. [All modes; Runtime|Test; pure/read]
	IrradianceVolume: IrradianceVolume?
	-- The effective active state including every ancestor. [All modes; Runtime|Test; pure/read]
	IsActive: (self: Entity) -> boolean
	-- The entity's local active state. [All modes; Runtime|Test; pure/read]
	IsActiveSelf: (self: Entity) -> boolean
	-- Whether this identity still names a live entity in this scene. [All modes; Runtime|Test; pure/read]
	IsValid: (self: Entity) -> boolean
	-- The entity's Light2D component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Light2D: Light2D?
	-- The entity's MassProperties component, or nil when absent. [All modes; Runtime|Test; pure/read]
	MassProperties: MassProperties?
	-- The entity's MaterialParameters component, or nil when absent. [All modes; Runtime|Test; pure/read]
	MaterialParameters: MaterialParameters?
	-- The entity's MeshCollider component, or nil when absent. [All modes; Runtime|Test; pure/read]
	MeshCollider: MeshCollider?
	-- The entity's MeshRenderer component, or nil when absent. [All modes; Runtime|Test; pure/read]
	MeshRenderer: MeshRenderer?
	-- The entity name; a written name is UTF-8 without NUL and at most 256 bytes. [All modes; Runtime|Test; pure/read; setter mutates]
	Name: string
	-- The entity's NavAccess component, or nil when absent. [All modes; Runtime|Test; pure/read]
	NavAccess: NavAccess?
	-- The entity's NavAgent component, or nil when absent. [All modes; Runtime|Test; pure/read]
	NavAgent: NavAgent?
	-- The entity's NavObstacle component, or nil when absent. [All modes; Runtime|Test; pure/read]
	NavObstacle: NavObstacle?
	-- The entity's NavPassage component, or nil when absent. [All modes; Runtime|Test; pure/read]
	NavPassage: NavPassage?
	-- The entity's ParticleEmitter component, or nil when absent. [All modes; Runtime|Test; pure/read]
	ParticleEmitter: ParticleEmitter?
	-- The entity's ParticleLook component, or nil when absent. [All modes; Runtime|Test; pure/read]
	ParticleLook: ParticleLook?
	-- The entity's ParticleWorld component, or nil when absent. [All modes; Runtime|Test; pure/read]
	ParticleWorld: ParticleWorld?
	-- The entity's PathJoint component, or nil when absent. [All modes; Runtime|Test; pure/read]
	PathJoint: PathJoint?
	-- The entity's PixelPerfectCamera component, or nil when absent. [All modes; Runtime|Test; pure/read]
	PixelPerfectCamera: PixelPerfectCamera?
	-- The entity's PlanarReflection component, or nil when absent. [All modes; Runtime|Test; pure/read]
	PlanarReflection: PlanarReflection?
	-- The entity's PointJoint component, or nil when absent. [All modes; Runtime|Test; pure/read]
	PointJoint: PointJoint?
	-- The entity's PointLight component, or nil when absent. [All modes; Runtime|Test; pure/read]
	PointLight: PointLight?
	-- The entity's PolygonCollider2D component, or nil when absent. [All modes; Runtime|Test; pure/read]
	PolygonCollider2D: PolygonCollider2D?
	-- The entity's PostProcess component, or nil when absent. [All modes; Runtime|Test; pure/read]
	PostProcess: PostProcess?
	-- The entity's PulleyJoint component, or nil when absent. [All modes; Runtime|Test; pure/read]
	PulleyJoint: PulleyJoint?
	-- The entity's RackAndPinionJoint component, or nil when absent. [All modes; Runtime|Test; pure/read]
	RackAndPinionJoint: RackAndPinionJoint?
	-- The entity's ReflectionProbe component, or nil when absent. [All modes; Runtime|Test; pure/read]
	ReflectionProbe: ReflectionProbe?
	-- Remove a removable component when no present component requires it. [All modes; Runtime|Test; mutates]
	RemoveComponent: (self: Entity, name: string) -> ()
	-- Remove a tag if present. [All modes; Runtime|Test; mutates]
	RemoveTag: (self: Entity, tag: string) -> ()
	-- The entity's RenderDistance component, or nil when absent. [All modes; Runtime|Test; pure/read]
	RenderDistance: RenderDistance?
	-- The entity's RenderLayer component, or nil when absent. [All modes; Runtime|Test; pure/read]
	RenderLayer: RenderLayer?
	-- The entity's RigidBody component, or nil when absent. [All modes; Runtime|Test; pure/read]
	RigidBody: RigidBody?
	-- The entity's RigidBody2D component, or nil when absent. [All modes; Runtime|Test; pure/read]
	RigidBody2D: RigidBody2D?
	-- The entity's Rope component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Rope: Rope?
	-- The entity's RopeRenderer component, or nil when absent. [All modes; Runtime|Test; pure/read]
	RopeRenderer: RopeRenderer?
	-- Change local active state and dispatch effective lifecycle transitions before returning. [All modes; Runtime|Test; mutates]
	SetActive: (self: Entity, active: boolean) -> ()
	-- Reparent to the last sibling, preserving world pose by default; synchronize effective lifecycle transitions. [All modes; Runtime|Test; mutates]
	SetParent: (self: Entity, parent: Entity?, keepWorld: boolean?) -> ()
	-- The entity's SixDofJoint component, or nil when absent. [All modes; Runtime|Test; pure/read]
	SixDofJoint: SixDofJoint?
	-- The entity's SkinnedMesh component, or nil when absent. [All modes; Runtime|Test; pure/read]
	SkinnedMesh: SkinnedMesh?
	-- The entity's Sky component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Sky: Sky?
	-- The entity's SliderJoint component, or nil when absent. [All modes; Runtime|Test; pure/read]
	SliderJoint: SliderJoint?
	-- The entity's SphereCollider component, or nil when absent. [All modes; Runtime|Test; pure/read]
	SphereCollider: SphereCollider?
	-- The entity's SpotLight component, or nil when absent. [All modes; Runtime|Test; pure/read]
	SpotLight: SpotLight?
	-- The entity's SpriteAnimator component, or nil when absent. [All modes; Runtime|Test; pure/read]
	SpriteAnimator: SpriteAnimator?
	-- The entity's SpriteRenderer component, or nil when absent. [All modes; Runtime|Test; pure/read]
	SpriteRenderer: SpriteRenderer?
	-- The entity's Static component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Static: Static?
	-- The entity's SubScene component, or nil when absent. [All modes; Runtime|Test; pure/read]
	SubScene: SubScene?
	-- The entity's SwingTwistJoint component, or nil when absent. [All modes; Runtime|Test; pure/read]
	SwingTwistJoint: SwingTwistJoint?
	-- The entity's Terrain component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Terrain: Terrain?
	-- The entity's TerrainCollider component, or nil when absent. [All modes; Runtime|Test; pure/read]
	TerrainCollider: TerrainCollider?
	-- The entity's Text component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Text: Text?
	-- The entity's TilemapCollider component, or nil when absent. [All modes; Runtime|Test; pure/read]
	TilemapCollider: TilemapCollider?
	-- The entity's TilemapRenderer component, or nil when absent. [All modes; Runtime|Test; pure/read]
	TilemapRenderer: TilemapRenderer?
	-- The entity's Trail component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Trail: Trail?
	-- The entity's Transform component, which every entity has. [All modes; Runtime|Test; pure/read]
	Transform: Transform
	-- The entity's UiButton component, or nil when absent. [All modes; Runtime|Test; pure/read]
	UiButton: UiButton?
	-- The entity's UiCanvas component, or nil when absent. [All modes; Runtime|Test; pure/read]
	UiCanvas: UiCanvas?
	-- The entity's UiImage component, or nil when absent. [All modes; Runtime|Test; pure/read]
	UiImage: UiImage?
	-- The entity's UiLayout component, or nil when absent. [All modes; Runtime|Test; pure/read]
	UiLayout: UiLayout?
	-- The entity's UiLayoutElement component, or nil when absent. [All modes; Runtime|Test; pure/read]
	UiLayoutElement: UiLayoutElement?
	-- The entity's UiMask component, or nil when absent. [All modes; Runtime|Test; pure/read]
	UiMask: UiMask?
	-- The entity's UiRawImage component, or nil when absent. [All modes; Runtime|Test; pure/read]
	UiRawImage: UiRawImage?
	-- The entity's UiRect component, or nil when absent. [All modes; Runtime|Test; pure/read]
	UiRect: UiRect?
	-- The entity's UiRotation component, or nil when absent. [All modes; Runtime|Test; pure/read]
	UiRotation: UiRotation?
	-- The entity's UiScrollView component, or nil when absent. [All modes; Runtime|Test; pure/read]
	UiScrollView: UiScrollView?
	-- The entity's UiSlider component, or nil when absent. [All modes; Runtime|Test; pure/read]
	UiSlider: UiSlider?
	-- The entity's UiText component, or nil when absent. [All modes; Runtime|Test; pure/read]
	UiText: UiText?
	-- The entity's UiTextInput component, or nil when absent. [All modes; Runtime|Test; pure/read]
	UiTextInput: UiTextInput?
	-- The entity's UiToggle component, or nil when absent. [All modes; Runtime|Test; pure/read]
	UiToggle: UiToggle?
	-- The entity's VehicleWheel component, or nil when absent. [All modes; Runtime|Test; pure/read]
	VehicleWheel: VehicleWheel?
	-- The entity's VolumetricFog component, or nil when absent. [All modes; Runtime|Test; pure/read]
	VolumetricFog: VolumetricFog?
	-- The entity's Water component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Water: Water?
	-- The entity's Weather component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Weather: Weather?
	-- The entity's WheeledVehicle component, or nil when absent. [All modes; Runtime|Test; pure/read]
	WheeledVehicle: WheeledVehicle?
	-- The entity's Wind component, or nil when absent. [All modes; Runtime|Test; pure/read]
	Wind: Wind?
	-- Compare UUIDs; equality does not authorize access to an expired scene. [All modes; Runtime|Test; pure/read]
	__eq: (self: Entity, other: Entity) -> boolean
end

-- The scene's image-based lighting and skybox (one per scene).
declare extern type Environment with
	-- The environment map; null lights the scene with FallbackColor. [All modes; Runtime|Test; pure/read; setter mutates]
	Environment: AssetRef?
	-- The linear ambient colour used when no environment map is assigned. [All modes; Runtime|Test; pure/read; setter mutates]
	FallbackColor: Color
	-- The unitless strength of the image-based lighting. [All modes; Runtime|Test; pure/read; setter mutates]
	Intensity: number
	-- The rotation of the environment about the +Y axis, in degrees. [All modes; Runtime|Test; pure/read; setter mutates]
	Rotation: number
	-- Whether cameras that clear to the skybox show the environment map. [All modes; Runtime|Test; pure/read; setter mutates]
	ShowSkybox: boolean
	-- How blurred the visible skybox is, from sharp (0) to fully blurred (1). [All modes; Runtime|Test; pure/read; setter mutates]
	SkyboxBlur: number
end

-- An authenticated immutable Field constructor descriptor.
declare extern type FieldDescriptor with
end

-- Welds the body of the RigidBody at or above the entity to another body or the world in the pose they have when it is first made, a weld that may break.
declare extern type FixedJoint with
	-- The weld's point in this entity's space, in metres (its scale applies). [All modes; Runtime|Test; pure/read; setter mutates]
	Anchor: vector
	-- The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakForce: number
	-- The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakTorque: number
	-- Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made. [All modes; Runtime|Test; pure/read; setter mutates]
	Broken: boolean
	-- Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideConnected: boolean
	-- The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedBody: Entity?
	-- The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce. [All modes; Runtime|Test; pure/read]
	GetForce: (self: FixedJoint) -> number
	-- The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque. [All modes; Runtime|Test; pure/read]
	GetTorque: (self: FixedJoint) -> number
	-- The joint's solver position steps: 0 is the world's 2; more corrects its drift harder. [All modes; Runtime|Test; pure/read; setter mutates]
	PositionSteps: number
	-- The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints'). [All modes; Runtime|Test; pure/read; setter mutates]
	VelocitySteps: number
end

-- The scene's distance and height fog, drawn over every surface, terrain, 3D sprite and, optionally, the skybox by view depth (one per scene).
declare extern type Fog with
	-- How much the environment's ambient light tints Color: 0 keeps Color, 1 multiplies it by the ambient light. Under an enabled Sky the light is the sky's horizon toward each view ray, so with a white Color and 1 the fogged distance meets the sky without a seam and darkens with it. [All modes; Runtime|Test; pure/read; setter mutates]
	AmbientTint: number
	-- The world height, in metres, where the height fog has HeightDensity. [All modes; Runtime|Test; pure/read; setter mutates]
	BaseHeight: number
	-- The fog's linear colour. [All modes; Runtime|Test; pure/read; setter mutates]
	Color: Color
	-- The distance fog's density: the share of light it absorbs per metre of view depth, as an exponent. [All modes; Runtime|Test; pure/read; setter mutates]
	Density: number
	-- Whether the skybox is fogged too, as if it lay infinitely far away. [All modes; Runtime|Test; pure/read; setter mutates]
	FogSkybox: boolean
	-- The height fog's density per metre at BaseHeight; 0 has no height fog. [All modes; Runtime|Test; pure/read; setter mutates]
	HeightDensity: number
	-- How fast the height fog thins above BaseHeight and thickens below it, per metre, as an exponent. [All modes; Runtime|Test; pure/read; setter mutates]
	HeightFalloff: number
	-- The most fog any point receives, from none (0) to fully fogged (1). [All modes; Runtime|Test; pure/read; setter mutates]
	MaxOpacity: number
	-- The view depth, in metres, where fog begins. [All modes; Runtime|Test; pure/read; setter mutates]
	StartDistance: number
	-- How strongly the fog glows toward the first directional light, or an enabled Sky's Sun, as a multiple of that light's colour times its intensity; 0 has no glow. [All modes; Runtime|Test; pure/read; setter mutates]
	SunGlow: number
	-- How tightly the sun glow gathers around the light's direction: higher is tighter. [All modes; Runtime|Test; pure/read; setter mutates]
	SunGlowExponent: number
end

-- A terrain's scatter: instances of a few meshes placed by foliage.edit, drawn instanced and culled by cell without an entity each, with optional static colliders.
declare extern type Foliage with
	-- Physics layer name from project settings, of every foliage body of the entity. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	CollisionLayer: string
	-- The friction coefficient of every foliage body of the entity; a contact uses the geometric mean of its two sides' values. [All modes; Runtime|Test; pure/read; setter mutates]
	Friction: number
	-- The .foliage asset holding where each layer's instances stand, in the terrain's local space; null draws and collides nothing (foliage.edit makes one at the first edit). [All modes; Runtime|Test; pure/read; setter mutates]
	Instances: AssetRef?
	-- At most sixteen layers; layer k draws and collides the instances' layer k, so reordering or removing layers reassigns or drops their instances. [All modes; Runtime|Test; pure/read; setter mutates]
	Layers: {{Mesh: AssetRef?, Materials: {AssetRef?}, CastShadows: boolean, ReceiveShadows: boolean, CullDistance: number, LodBias: number, ShadowLodOffset: number, FadeWidth: number, Collider: FoliageCollider, ColliderRadius: number, ColliderHeight: number, ColliderHalfExtents: vector, ColliderOffset: vector, Spacing: number, LayerDensities: {number}, MinSlope: number, MaxSlope: number, MinHeight: number, MaxHeight: number, MinScale: number, MaxScale: number, RandomYaw: boolean, AlignToNormal: number, SinkDepth: number, Seed: number}}
	-- The bounciness of every foliage body of the entity, from 0 to 1; a contact uses the larger of its two sides' values. [All modes; Runtime|Test; pure/read; setter mutates]
	Restitution: number
end

-- Couples two HingeJoints so the first turns Ratio times as far as the second, carrying torque both ways, like two meshing gears: a jammed gear stops the train and a crank feels its load. Put it on its own entity, usually a child of the mechanism.
declare extern type GearJoint with
	-- The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakTorque: number
	-- Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made. [All modes; Runtime|Test; pure/read; setter mutates]
	Broken: boolean
	-- Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideConnected: boolean
	-- The entity of the other gear's HingeJoint, on another body. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedHinge: Entity?
	-- How far the gears are out of mesh after the last physics step, in degrees of Hinge's turn: its turn from where they meshed less Ratio times ConnectedHinge's (0 in mesh; the solver keeps it near 0). [All modes; Runtime|Test; pure/read]
	GetError: (self: GearJoint) -> number
	-- The torque the coupling applied to Hinge's gear over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque. [All modes; Runtime|Test; pure/read]
	GetTorque: (self: GearJoint) -> number
	-- The entity of this gear's HingeJoint. [All modes; Runtime|Test; pure/read; setter mutates]
	Hinge: Entity?
	-- The joint's solver position steps: 0 is the world's 2; more corrects its drift harder. [All modes; Runtime|Test; pure/read; setter mutates]
	PositionSteps: number
	-- Hinge's turns per turn of ConnectedHinge, each about its own hinge's Axis: negative when they turn opposite ways (two meshing gears: -teethConnected / teethThis). [All modes; Runtime|Test; pure/read; setter mutates]
	Ratio: number
	-- The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints'). [All modes; Runtime|Test; pure/read; setter mutates]
	VelocitySteps: number
end

-- Joins the body of the RigidBody at or above the entity to another body or the world so it only turns about an axis, like a door or a trap door, with optional limits, motor and breaking.
declare extern type HingeJoint with
	-- The hinge's pivot in this entity's space, in metres (its scale applies). [All modes; Runtime|Test; pure/read; setter mutates]
	Anchor: vector
	-- The axis the body turns about, in this entity's space; positive angles turn it by the right-hand rule. Normalized when used; a zero axis makes the joint invalid. [All modes; Runtime|Test; pure/read; setter mutates]
	Axis: vector
	-- The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakForce: number
	-- The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakTorque: number
	-- Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made. [All modes; Runtime|Test; pure/read; setter mutates]
	Broken: boolean
	-- Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideConnected: boolean
	-- The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedBody: Entity?
	-- The hinge's angle in degrees from the pose it was made in, positive by the right-hand rule about Axis, after the last physics step. [All modes; Runtime|Test; pure/read]
	GetAngle: (self: HingeJoint) -> number
	-- The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce. [All modes; Runtime|Test; pure/read]
	GetForce: (self: HingeJoint) -> number
	-- The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque. [All modes; Runtime|Test; pure/read]
	GetTorque: (self: HingeJoint) -> number
	-- The damping ratio of the limits' spring: 0 oscillates, 1 is critically damped. [All modes; Runtime|Test; pure/read; setter mutates]
	LimitDamping: number
	-- The frequency of the spring that softens the limits, in hertz: 0 holds them rigidly; above 0 the joint gives past a limit and springs back, and equal limits hold it to that pose like a spring. [All modes; Runtime|Test; pure/read; setter mutates]
	LimitFrequency: number
	-- The smallest angle, in degrees from the authored pose, while UseLimits holds. [All modes; Runtime|Test; pure/read; setter mutates]
	LowerAngle: number
	-- The friction torque, in newton metres, that resists turning while the motor is Off. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxFrictionTorque: number
	-- What the motor does: Off, drive to a target velocity, or drive to a target through a spring. [All modes; Runtime|Test; pure/read; setter mutates]
	Motor: JointMotorMode
	-- The damping ratio of the Position motor's spring: 0 oscillates, 1 is critically damped. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorDamping: number
	-- Which way the motor may push: Both, or only the Positive or Negative way, so it drives the joint one way and lets it go the other. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorDirection: JointMotorDirection
	-- The frequency of the spring a Position motor drives with, in hertz: higher is stiffer (2 Hz is Jolt's default). [All modes; Runtime|Test; pure/read; setter mutates]
	MotorFrequency: number
	-- The most torque the motor applies, in newton metres. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorMaxTorque: number
	-- The angle a Position motor drives to, in degrees from the authored pose; clamped to the limits while UseLimits holds. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorTargetAngle: number
	-- The angular velocity a Velocity motor drives to, in degrees per second. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorTargetVelocity: number
	-- The joint's solver position steps: 0 is the world's 2; more corrects its drift harder. [All modes; Runtime|Test; pure/read; setter mutates]
	PositionSteps: number
	-- The largest angle, in degrees from the authored pose, while UseLimits holds; equal limits without a LimitFrequency make the joint invalid (use a FixedJoint). [All modes; Runtime|Test; pure/read; setter mutates]
	UpperAngle: number
	-- Whether the angle stays between LowerAngle and UpperAngle. [All modes; Runtime|Test; pure/read; setter mutates]
	UseLimits: boolean
	-- The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints'). [All modes; Runtime|Test; pure/read; setter mutates]
	VelocitySteps: number
end

-- A box of baked irradiance probes that lights the diffuse surfaces inside it with the light their surroundings bounce; lighting.bake bakes it.
declare extern type IrradianceVolume with
	-- The distance inside the box's faces over which its light fades to the Environment's, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	BlendDistance: number
	-- The baked volume that lighting.bake writes beside the scene and assigns; null (not baked) lights nothing. [All modes; Runtime|Test; pure/read; setter mutates]
	Data: AssetRef?
	-- The unitless strength of the baked indirect light. [All modes; Runtime|Test; pure/read; setter mutates]
	Intensity: number
	-- The probes along the box's local X axis, the outer ones on its faces. [All modes; Runtime|Test; pure/read; setter mutates]
	ProbeCountX: number
	-- The probes along the box's local Y axis, the outer ones on its faces. [All modes; Runtime|Test; pure/read; setter mutates]
	ProbeCountY: number
	-- The probes along the box's local Z axis, the outer ones on its faces. [All modes; Runtime|Test; pure/read; setter mutates]
	ProbeCountZ: number
	-- The box's size in metres, centred on the entity in its local axes. [All modes; Runtime|Test; pure/read; setter mutates]
	Size: vector
end

-- A 2D light: lights the lit sprites and tilemaps of the view, never unlit ones; no shadows.
declare extern type Light2D with
	-- The light's linear colour. [All modes; Runtime|Test; pure/read; setter mutates]
	Color: Color
	-- Point: the fraction of the radius, from its edge inward, over which the light fades smoothly to nothing; 0 is a hard edge. [All modes; Runtime|Test; pure/read; setter mutates]
	Falloff: number
	-- Point: how far above the lit plane the light sits, in world units; only normal-mapped sprites read it. [All modes; Runtime|Test; pure/read; setter mutates]
	Height: number
	-- How strong the light is: its colour is multiplied by this, so values above 1 overbright. [All modes; Runtime|Test; pure/read; setter mutates]
	Intensity: number
	-- Point: how far the light reaches from the entity, in world units. [All modes; Runtime|Test; pure/read; setter mutates]
	Radius: number
	-- Whether the light is a point light around the entity or a global light of the whole view. [All modes; Runtime|Test; pure/read; setter mutates]
	Type: Light2DType
end

-- Moves the centre of mass of the entity's Dynamic RigidBody away from its colliders' and scales its inertia, so a vehicle or a boat with a lowered centre of mass stays upright.
declare extern type MassProperties with
	-- Added to the centre of mass the colliders give the body, in metres along the entity's own axes (its rotation, never its scale); the colliders and the entity stay where they are. A negative Y lowers it. Only a Dynamic RigidBody uses it. [All modes; Runtime|Test; pure/read; setter mutates]
	CenterOfMassOffset: vector
	-- Scales the body's inertia about each of the entity's own axes, after the centre of mass moved: below 1 the body turns more readily about that axis, above 1 less. [All modes; Runtime|Test; pure/read; setter mutates]
	InertiaScale: vector
end

-- Per-entity overrides on top of every material of the entity's MeshRenderer: a tint, an added glow, a texture offset and scroll, a dissolve with a glowing edge, and a dithered fade; they keep instancing and work on skinned meshes.
declare extern type MaterialParameters with
	-- How much of the surface has dissolved, from 0 (none) to 1 (all), by a built-in noise over the first texture coordinates; shadows dissolve too. [All modes; Runtime|Test; pure/read; setter mutates]
	DissolveAmount: number
	-- The linear colour of the glow along the dissolve's edge, scaled by DissolveEdgeStrength. [All modes; Runtime|Test; pure/read; setter mutates]
	DissolveEdgeColor: Color
	-- How bright the dissolve's edge glows: DissolveEdgeColor times this, in the units of a material's emission. [All modes; Runtime|Test; pure/read; setter mutates]
	DissolveEdgeStrength: number
	-- How wide the glowing edge is, as the share of the noise just above DissolveAmount that glows; 0 draws no edge. [All modes; Runtime|Test; pure/read; setter mutates]
	DissolveEdgeWidth: number
	-- How many times the dissolve noise repeats per unit of the mesh's first texture coordinates. [All modes; Runtime|Test; pure/read; setter mutates]
	DissolveNoiseScale: number
	-- The linear colour of the glow added to every material's emission, scaled by EmissiveStrength. [All modes; Runtime|Test; pure/read; setter mutates]
	Emissive: Color
	-- How bright the added glow is: Emissive times this, in the units of a material's emission; 0 adds none. [All modes; Runtime|Test; pure/read; setter mutates]
	EmissiveStrength: number
	-- The fade, from 1 (solid) to 0 (gone): a dithered see-through pattern on Opaque and Mask materials, which keep their depth, sorting and shadow, and a factor of a Blend material's alpha. [All modes; Runtime|Test; pure/read; setter mutates]
	Opacity: number
	-- The linear colour that multiplies the base colour of every material. [All modes; Runtime|Test; pure/read; setter mutates]
	Tint: Color
	-- Added to every map's texture coordinates after the material's own scale and offset; whole units repeat the texture. [All modes; Runtime|Test; pure/read; setter mutates]
	UVOffset: vector
	-- How fast the texture coordinates move, in texture units per second of the world's clock, added to UVOffset; it advances in play only, and holds while the world is paused. [All modes; Runtime|Test; pure/read; setter mutates]
	UVScroll: vector
end

-- A collider shaped like a mesh: its convex hull, or the exact triangles for Static and Kinematic bodies.
declare extern type MeshCollider with
	-- Whether the convex hull is used; a non-convex mesh collider needs a Static or Kinematic body. [All modes; Runtime|Test; pure/read; setter mutates]
	Convex: boolean
	-- Whether the collider only detects overlaps instead of colliding. [All modes; Runtime|Test; pure/read; setter mutates]
	IsTrigger: boolean
	-- The collision mesh; null uses the entity's MeshRenderer mesh. [All modes; Runtime|Test; pure/read; setter mutates]
	Mesh: AssetRef?
end

-- Draws a mesh asset with one material per submesh.
declare extern type MeshRenderer with
	-- Whether the mesh casts shadows. [All modes; Runtime|Test; pure/read; setter mutates]
	CastShadows: boolean
	-- Read a 1-based material slot, resolving an absent or null override to the mesh default. [All modes; Runtime|Test; pure/read]
	GetMaterial: (self: MeshRenderer, index: number) -> AssetRef?
	-- One material per submesh; an empty list or a null slot uses the mesh's default material for that submesh. [All modes; Runtime|Test; pure/read; setter mutates]
	Materials: {AssetRef?}
	-- The mesh to draw; null draws nothing. [All modes; Runtime|Test; pure/read; setter mutates]
	Mesh: AssetRef?
	-- Whether shadows fall on the mesh. [All modes; Runtime|Test; pure/read; setter mutates]
	ReceiveShadows: boolean
	-- Override an existing 1-based mesh or explicit material slot; nil restores the mesh default. [All modes; Runtime|Test; mutates]
	SetMaterial: (self: MeshRenderer, index: number, asset: AssetRef?) -> ()
	-- Whether the mesh is drawn at all. [All modes; Runtime|Test; pure/read; setter mutates]
	Visible: boolean
end

-- The passages the entity may use and avoid: an Engine NavAgent's moves follow it, and a query's options take it with Access.
declare extern type NavAccess with
	-- Keys whose NavPassages the entity never passes, open or not (a cellar's ladder it keeps off); at most 32 keys of 1 to 32 bytes. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Avoid: {string}
	-- NavPassages the entity never passes, open or not (a footbridge without a key); at most 32. [All modes; Runtime|Test; pure/read; setter mutates]
	AvoidPassages: {Entity?}
	-- The keys the entity holds: a closed NavPassage whose Key is one of them passes; at most 32 keys of 1 to 32 bytes. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Keys: {string}
end

-- An agent of the crowd: each tick the engine avoids every other agent and NavObstacle at DesiredVelocity, moves the entity by Move and writes Velocity.
declare extern type NavAgent with
	-- The Navigation component's agent type whose mesh an Engine agent walks and whose height (and radius when Radius is 0) it takes, at most 64 bytes; empty: the mesh's first. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	AgentType: string
	-- Whether the agent avoids the others; false walks DesiredVelocity through the crowd, its neighbours taking the whole avoidance. [All modes; Runtime|Test; pure/read; setter mutates]
	Avoidance: boolean
	-- The velocity the script wants, in metres per second (toward its path's next corner); its horizontal part is avoided with. [All modes; Runtime|Test; pure/read; setter mutates]
	DesiredVelocity: vector
	-- How fast the agent's velocity changes, in metres per second squared. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxAcceleration: number
	-- The fastest the agent moves, in metres per second. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxSpeed: number
	-- An Engine agent never enters the mesh where its surface dips below this height, in metres (a tide's water line). [All modes; Runtime|Test; pure/read; setter mutates]
	MinY: number
	-- How the engine moves the agent: along the mesh, through its CharacterController, or not at all. [All modes; Runtime|Test; pure/read; setter mutates]
	Move: NavAgentMove
	-- Of two neighbours apart, the one of lower Priority takes the whole avoidance and equals take half each; two that already overlap share it, and their separation, equally. [All modes; Runtime|Test; pure/read; setter mutates]
	Priority: number
	-- The agent's radius in the crowd, in metres; 0 takes its agent type's (0.5 m without one). [All modes; Runtime|Test; pure/read; setter mutates]
	Radius: number
	-- The horizontal velocity the engine gave the agent at the last tick, in metres per second; written by the engine only. [All modes; Runtime|Test; pure/read]
	Velocity: vector
end

-- A cylinder or box that every NavAgent avoids and Navigation.FindPath {AroundObstacles = true} routes round; it never changes the navigation mesh.
declare extern type NavObstacle with
	-- Half the box's size along the entity's axes, in metres; the entity's scale applies and its rotation's yaw turns it. [All modes; Runtime|Test; pure/read; setter mutates]
	HalfExtents: vector
	-- The cylinder's height, centred on the entity, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	Height: number
	-- The cylinder's radius, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	Radius: number
	-- A cylinder (Radius and Height) or a box (HalfExtents), centred on the entity. [All modes; Runtime|Test; pure/read; setter mutates]
	Shape: NavObstacleShape
end

-- A doorway, gate or bridge the next bake marks in the navigation mesh, which scripts open and close at run time: a closed passage is a wall to paths and the crowd, except for the queries and agents that hold its Key.
declare extern type NavPassage with
	-- Whether a Box NavObstacle covering the passage's baked box also closes it (a handcart in a lane); a Cylinder (a walker) never does. [All modes; Runtime|Test; pure/read; setter mutates]
	ClosedByObstacles: boolean
	-- The key that passes the passage while it is closed (NavAccess.Keys, a query's Keys), at most 32 bytes; empty: none passes it closed (a jammed lock). A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Key: string
	-- Whether paths and Engine agents pass; a closed passage is a wall but to the queries and agents that hold its Key, from the next NavigationAgents phase. [All modes; Runtime|Test; pure/read; setter mutates]
	Open: boolean
end

-- Emits camera-facing textured particles from the entity: a presentation-only, seeded simulation that never changes the state hash and has no gameplay collision.
declare extern type ParticleEmitter with
	-- The acceleration of every live particle, in metres per second squared, in the SimulationSpace (set (0, -9.81, 0) for gravity). [All modes; Runtime|Test; pure/read; setter mutates]
	Acceleration: vector
	-- How particles are blended into the image. [All modes; Runtime|Test; pure/read; setter mutates]
	Blend: ParticleBlend
	-- The Box shape's half extents, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	BoxHalfExtents: vector
	-- Particles emitted at once at the start of each cycle, at most MaxParticles. [All modes; Runtime|Test; pure/read; setter mutates]
	Burst: number
	-- Kill every live particle and drop the queued emits; the emission cycle and the random stream go on. [All modes; Runtime|Test; mutates]
	Clear: (self: ParticleEmitter) -> ()
	-- At most eight colour keys over a particle's life, in ascending Time, interpolated linearly; empty keeps particles white and opaque. [All modes; Runtime|Test; pure/read; setter mutates]
	ColorOverLife: {{Time: number, Color: Color}}
	-- The Cone shape's half angle from the local -Z axis, in degrees. [All modes; Runtime|Test; pure/read; setter mutates]
	ConeAngle: number
	-- How quickly particles slow down, per second. [All modes; Runtime|Test; pure/read; setter mutates]
	Drag: number
	-- The length of one emission cycle, in seconds; Burst is emitted at each cycle's start. [All modes; Runtime|Test; pure/read; setter mutates]
	Duration: number
	-- Queue count particles (1 to 4096) for the next Particles phase, whether the emitter is Playing, looping or finished; an emitter without particles yet starts at that phase. A count outside its range raises an error. Particles are presentation, so the simulated state does not change. [All modes; Runtime|Test; mutates]
	Emit: (self: ParticleEmitter, count: number) -> ()
	-- Read the live particles after the last Particles phase (0 before the first). Particles are presentation state the frame phase advances, so the count depends on frame pacing: it raises an error in a fixed-step callback (OnFixedUpdate, a task, a physics, animation or UI event) and is read in OnUpdate, OnLateUpdate or a test case; never let it drive gameplay. [All modes; Runtime|Test; pure/read]
	GetParticleCount: (self: ParticleEmitter) -> number
	-- The range a new particle's lifetime is drawn from, in seconds: (minimum, maximum). [All modes; Runtime|Test; pure/read; setter mutates]
	Lifetime: vector
	-- Whether emission repeats every Duration seconds; otherwise it stops after one cycle. [All modes; Runtime|Test; pure/read; setter mutates]
	Loop: boolean
	-- The most particles alive at once; beyond it no new particle is emitted until one dies. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxParticles: number
	-- Whether the emitter emits; live particles finish their lives either way. [All modes; Runtime|Test; pure/read; setter mutates]
	Playing: boolean
	-- Particles emitted per second while playing. [All modes; Runtime|Test; pure/read; setter mutates]
	Rate: number
	-- Seeds the emitter's random stream together with the entity's id, so a replay shows the same particles in every build. [All modes; Runtime|Test; pure/read; setter mutates]
	Seed: number
	-- Where new particles start and which way they move. [All modes; Runtime|Test; pure/read; setter mutates]
	Shape: ParticleEmitterShape
	-- The radius of the Sphere shape and of the Cone shape's base disc, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	ShapeRadius: number
	-- Whether live particles stay where they were emitted or move with the emitter. [All modes; Runtime|Test; pure/read; setter mutates]
	SimulationSpace: ParticleSimulationSpace
	-- The range a new particle's size is drawn from, in metres: (minimum, maximum). [All modes; Runtime|Test; pure/read; setter mutates]
	Size: vector
	-- At most eight size factors over a particle's life, in ascending Time, interpolated linearly; empty keeps the start size. [All modes; Runtime|Test; pure/read; setter mutates]
	SizeOverLife: {{Time: number, Size: number}}
	-- The range a new particle's speed is drawn from, in metres per second: (minimum, maximum). [All modes; Runtime|Test; pure/read; setter mutates]
	Speed: vector
	-- The particle's texture; null uses the built-in soft disc (engine://Textures/Particle). [All modes; Runtime|Test; pure/read; setter mutates]
	Texture: AssetRef?
end

-- How the entity's ParticleEmitter's particles look: a flipbook from a sprite sheet, rotation and spin, soft edges against the scene, alignment and HDR intensity. Presentation only, like the emitter.
declare extern type ParticleLook with
	-- How each particle's quad is laid: facing the camera, along its velocity, or flat. [All modes; Runtime|Test; pure/read; setter mutates]
	Alignment: ParticleAlignment
	-- How a Lit particle scatters its lights: above 0 toward the eye (backlit spray glows), below 0 back toward the light, 0 evenly. [All modes; Runtime|Test; pure/read; setter mutates]
	Anisotropy: number
	-- Whether OverLife cross-fades each frame into the next, so a short range plays smoothly. [All modes; Runtime|Test; pure/read; setter mutates]
	BlendFrames: boolean
	-- The first frame of the flipbook's range, an index into the sheet's frames. [All modes; Runtime|Test; pure/read; setter mutates]
	FirstFrame: number
	-- The number of frames in the flipbook's range; 0 takes every frame from FirstFrame to the sheet's last. [All modes; Runtime|Test; pure/read; setter mutates]
	FrameCount: number
	-- How many times OverLife plays the frame range over a particle's life. [All modes; Runtime|Test; pure/read; setter mutates]
	FrameCycles: number
	-- Whether the range plays over each particle's life or one frame is picked per particle. [All modes; Runtime|Test; pure/read; setter mutates]
	FrameMode: ParticleFrameMode
	-- Multiplies the particles' colour (not their opacity), so above 1 they are brighter than white and bloom. [All modes; Runtime|Test; pure/read; setter mutates]
	Intensity: number
	-- Whether the particles take the view's lights (Lit: the sun, its shadows, spot and point lights and the ambient light) or draw their colour as it is (Unlit, the default). [All modes; Runtime|Test; pure/read; setter mutates]
	Lighting: ParticleLighting
	-- The depth over which a particle fades out as it nears the surface behind it, in metres; 0 cuts it hard where it meets it. [All modes; Runtime|Test; pure/read; setter mutates]
	SoftDistance: number
	-- The range a new particle's spin is drawn from, in degrees per second: (minimum, maximum); positive turns counter-clockwise as seen. [All modes; Runtime|Test; pure/read; setter mutates]
	Spin: vector
	-- The flipbook's sprite sheet, whose frames replace the emitter's Texture; null draws the emitter's Texture whole. [All modes; Runtime|Test; pure/read; setter mutates]
	SpriteSheet: AssetRef?
	-- The range a new particle's angle is drawn from, in degrees: (minimum, maximum); positive turns counter-clockwise as seen. [All modes; Runtime|Test; pure/read; setter mutates]
	StartRotation: vector
	-- With Velocity alignment, the quad's length is its size plus its speed across the view times this, in seconds. [All modes; Runtime|Test; pure/read; setter mutates]
	VelocityStretch: number
end

-- How the entity's ParticleEmitter's particles meet the world: collision with terrains, water and a plane (never meshes), bounce, sub-emitted particles at each contact and the scene wind. Presentation only, like the emitter.
declare extern type ParticleWorld with
	-- The share of a bouncing particle's speed into the ground that it keeps away from it, along the ground's normal. [All modes; Runtime|Test; pure/read; setter mutates]
	Bounce: number
	-- Whether particles reach the horizontal plane at PlaneHeight. [All modes; Runtime|Test; pure/read; setter mutates]
	CollidePlane: boolean
	-- Whether particles reach the surface of every enabled Terrain (its holes let them through). [All modes; Runtime|Test; pure/read; setter mutates]
	CollideTerrain: boolean
	-- Whether particles reach the surface of the water that holds them. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideWater: boolean
	-- The share of a bouncing particle's speed along the ground that the contact takes away. [All modes; Runtime|Test; pure/read; setter mutates]
	Friction: number
	-- The world height of the plane CollidePlane enables, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	PlaneHeight: number
	-- Whether a particle that reaches the ground dies or bounces. [All modes; Runtime|Test; pure/read; setter mutates]
	Response: ParticleCollisionResponse
	-- The particles each contact sub-emits. [All modes; Runtime|Test; pure/read; setter mutates]
	SubEmitCount: number
	-- An entity with a ParticleEmitter that spawns SubEmitCount particles at each contact, at the tick after it; null: none. [All modes; Runtime|Test; pure/read; setter mutates]
	SubEmitter: Entity?
	-- How quickly the scene Wind carries the particles: the share per second of the difference between their horizontal velocity and the wind's that they take; 0 ignores the wind. [All modes; Runtime|Test; pure/read; setter mutates]
	WindInfluence: number
end

-- Makes a point of the body ride a Hermite path held by another body or the world, like a mine cart on its track; the path is fixed where it stands when the joint is first made, and the body attaches at the path point nearest its anchor.
declare extern type PathJoint with
	-- The point of this body that rides the path, in this entity's space, in metres (its scale applies). The motor's spring forms from the body's effective mass at this point, its rotation included, so an anchor far from the centre of a light body softens a Position motor a lot: keep it near the centre. [All modes; Runtime|Test; pure/read; setter mutates]
	Anchor: vector
	-- The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakForce: number
	-- The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakTorque: number
	-- Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made. [All modes; Runtime|Test; pure/read; setter mutates]
	Broken: boolean
	-- Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideConnected: boolean
	-- The entity whose body holds the path: the body of the RigidBody at or above it, else the static body its colliders belong to; null fixes the path in the world. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedBody: Entity?
	-- The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce. [All modes; Runtime|Test; pure/read]
	GetForce: (self: PathJoint) -> number
	-- The path's length in metres (a looping path's back to its first point). [All modes; Runtime|Test; pure/read]
	GetPathLength: (self: PathJoint) -> number
	-- Where the body rides, in metres along the path from its first point, after the last physics step. [All modes; Runtime|Test; pure/read]
	GetPathPosition: (self: PathJoint) -> number
	-- The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque. It leaves out the turning the path does at each position step, so a body a ToPath track turns at a steady rate reads near 0. [All modes; Runtime|Test; pure/read]
	GetTorque: (self: PathJoint) -> number
	-- Whether the path closes from its last point back to its first. [All modes; Runtime|Test; pure/read; setter mutates]
	Looping: boolean
	-- The friction force, in newtons, that resists riding the path while the motor is Off. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxFrictionForce: number
	-- What the motor does: Off, drive to a target velocity, or drive to a target through a spring. [All modes; Runtime|Test; pure/read; setter mutates]
	Motor: JointMotorMode
	-- The damping ratio of the Position motor's spring: 0 oscillates, 1 is critically damped. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorDamping: number
	-- Which way the motor may push: Both, or only the Positive or Negative way, so it drives the joint one way and lets it go the other. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorDirection: JointMotorDirection
	-- The frequency of the spring a Position motor drives with, in hertz: higher is stiffer (2 Hz is Jolt's default). [All modes; Runtime|Test; pure/read; setter mutates]
	MotorFrequency: number
	-- The most force the motor applies, in newtons. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorMaxForce: number
	-- The place a Position motor drives to, in metres along the path from its first point; wrapped by a looping path's length, clamped to another's. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorTargetPosition: number
	-- The speed a Velocity motor drives along the path, in metres per second. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorTargetVelocity: number
	-- The path's points in this entity's space: at least 2, consecutive ones (and a looping path's ends) at least 1 mm apart, every tangent nonzero and every normal across its tangent. [All modes; Runtime|Test; pure/read; setter mutates]
	Points: {{Position: vector, Tangent: vector, Normal: vector}}
	-- The joint's solver position steps: 0 is the world's 2; more corrects its drift harder. [All modes; Runtime|Test; pure/read; setter mutates]
	PositionSteps: number
	-- What the joint does with the body's rotation. [All modes; Runtime|Test; pure/read; setter mutates]
	Rotation: PathJointRotation
	-- The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints'). [All modes; Runtime|Test; pure/read; setter mutates]
	VelocitySteps: number
end

-- Renders the entity's camera at a reference resolution, upscaled by the largest whole factor that fits the view in a letterbox.
declare extern type PixelPerfectCamera with
	-- The linear colour of the bars around the upscaled image. [All modes; Runtime|Test; pure/read; setter mutates]
	LetterboxColor: Color
	-- How many scene pixels make one world unit; sprites of the same PixelsPerUnit map each texel to one pixel. [All modes; Runtime|Test; pure/read; setter mutates]
	PixelsPerUnit: number
	-- The height the scene renders at, in pixels; the orthographic view is this many pixels of PixelsPerUnit high. [All modes; Runtime|Test; pure/read; setter mutates]
	ReferenceHeight: number
	-- The width the scene renders at, in pixels. [All modes; Runtime|Test; pure/read; setter mutates]
	ReferenceWidth: number
end

-- Makes the flat surface this entity's MeshRenderer draws a true mirror: each view renders the scene again from its camera mirrored in the plane, clipped at the plane, and the surface reflects that image in place of its probe and screen-space reflections, blurred by its roughness. At most 4 mirrors a view render, the largest on screen first; the others, and those out of view or seen from behind, reflect the probes and screen-space reflections as before. On an entity with a Water, the water reflects in its base plane (its Normal and Offset are not read).
declare extern type PlanarReflection with
	-- The plane's normal, pointing out of the reflecting side, in this entity's local axes (the built-in Quad faces +Z, the Plane +Y). Normalized when used; it must not be zero. Not read on a Water, which reflects in its base plane. [All modes; Runtime|Test; pure/read; setter mutates]
	Normal: vector
	-- The plane's distance from the entity's origin along Normal, in metres of the entity's local space (its scale applies): the mirror's surface for a glass that does not pass through its origin, such as one face of a thin box. Not read on a Water. [All modes; Runtime|Test; pure/read; setter mutates]
	Offset: number
	-- The reflection's size as a share of the view's scene resolution: 0.5 renders it at half the width and height, a quarter of the pixels. [All modes; Runtime|Test; pure/read; setter mutates]
	ResolutionScale: number
end

-- Holds a point of the body of the RigidBody at or above the entity to another body or the world, every rotation free: a ball and socket, like a sling's leg or a chain link.
declare extern type PointJoint with
	-- The ball's centre in this entity's space, in metres (its scale applies). [All modes; Runtime|Test; pure/read; setter mutates]
	Anchor: vector
	-- The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakForce: number
	-- Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made. [All modes; Runtime|Test; pure/read; setter mutates]
	Broken: boolean
	-- Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideConnected: boolean
	-- The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedBody: Entity?
	-- The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce. [All modes; Runtime|Test; pure/read]
	GetForce: (self: PointJoint) -> number
	-- The joint's solver position steps: 0 is the world's 2; more corrects its drift harder. [All modes; Runtime|Test; pure/read; setter mutates]
	PositionSteps: number
	-- The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints'). [All modes; Runtime|Test; pure/read; setter mutates]
	VelocitySteps: number
end

-- A light shining in every direction from the entity.
declare extern type PointLight with
	-- Whether the light casts soft shadows (a view shadows its 16 most important point lights, the four most important at full resolution; the shadow budget applies). [All modes; Runtime|Test; pure/read; setter mutates]
	CastShadows: boolean
	-- The linear light colour. [All modes; Runtime|Test; pure/read; setter mutates]
	Color: Color
	-- The unitless brightness multiplied with Color. [All modes; Runtime|Test; pure/read; setter mutates]
	Intensity: number
	-- The distance at which the light's falloff reaches zero, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	Range: number
	-- The radius of the emitting sphere, in metres; widens highlights and shadow penumbrae. [All modes; Runtime|Test; pure/read; setter mutates]
	SourceRadius: number
end

-- A convex polygon collider in the entity's XY plane.
declare extern type PolygonCollider2D with
	-- The polygon's rotation about the entity's Z axis, counter-clockwise, in degrees. [All modes; Runtime|Test; pure/read; setter mutates]
	Angle: number
	-- Whether the collider only detects overlaps instead of colliding. [All modes; Runtime|Test; pure/read; setter mutates]
	IsTrigger: boolean
	-- Where the polygon's origin sits relative to the entity, in its XY plane. [All modes; Runtime|Test; pure/read; setter mutates]
	Offset: vector
	-- The points whose convex hull is the collider, 3 to 64 of them, in the collider's own space before Offset and Angle. [All modes; Runtime|Test; pure/read; setter mutates]
	Points: {vector}
end

-- The scene's exposure (manual or automatic), tone mapping and grading, ambient occlusion, reflections, bloom and anti-aliasing (one per scene).
declare extern type PostProcess with
	-- How edges are anti-aliased: none, FXAA (the default) or TAA. [All modes; Runtime|Test; pure/read; setter mutates]
	AntiAliasing: AntiAliasing
	-- The most exposure automatic exposure may adapt to, in stops: how far it may brighten a dark scene. Lower it to keep a night dark, since the metered exposure lifts any scene toward middle grey. [All modes; Runtime|Test; pure/read; setter mutates]
	AutoExposureMaxEV: number
	-- The least exposure automatic exposure may adapt to, in stops: it lifts only a scene whose metered exposure is below it, so lowering it never darkens a night (AutoExposureMaxEV bounds a night's brightening). [All modes; Runtime|Test; pure/read; setter mutates]
	AutoExposureMinEV: number
	-- How many stops per second automatic exposure adapts towards a brighter or a darker exposure. [All modes; Runtime|Test; pure/read; setter mutates]
	AutoExposureSpeedDown: number
	-- How many stops per second automatic exposure adapts towards a brighter or a darker exposure. [All modes; Runtime|Test; pure/read; setter mutates]
	AutoExposureSpeedUp: number
	-- Whether bright areas bloom. [All modes; Runtime|Test; pure/read; setter mutates]
	BloomEnabled: boolean
	-- How much of the bloom is blended into the image. [All modes; Runtime|Test; pure/read; setter mutates]
	BloomIntensity: number
	-- The exposure compensation in stops: the image is multiplied by 2^EV. [All modes; Runtime|Test; pure/read; setter mutates]
	ExposureEV: number
	-- Manual exposure, or automatic exposure from the image's luminance histogram. [All modes; Runtime|Test; pure/read; setter mutates]
	ExposureMode: ExposureMode
	-- The colour-grading LUT applied after the tone mapping curve; null grades nothing. [All modes; Runtime|Test; pure/read; setter mutates]
	Lut: AssetRef?
	-- How much of the graded colour replaces the ungraded one, from 0 to 1. [All modes; Runtime|Test; pure/read; setter mutates]
	LutIntensity: number
	-- Whether screen-space ambient occlusion (GTAO) is applied. It darkens the environment's image-based light only (the Environment's FallbackColor ambient without a map), never direct lights. [All modes; Runtime|Test; pure/read; setter mutates]
	SsaoEnabled: boolean
	-- The strength of the ambient occlusion, which darkens the environment's image-based light only, never direct lights. [All modes; Runtime|Test; pure/read; setter mutates]
	SsaoIntensity: number
	-- The ambient occlusion sample count. [All modes; Runtime|Test; pure/read; setter mutates]
	SsaoQuality: SsaoQuality
	-- The world-space radius within which ambient occlusion is sampled, in metres. An occluder further than this in front of a surface casts little occlusion on it: set it above the depth gap between the pieces and the surface behind them. [All modes; Runtime|Test; pure/read; setter mutates]
	SsaoRadius: number
	-- Whether glossy surfaces reflect what is on screen (screen-space reflections), falling back to the probes where a ray misses. [All modes; Runtime|Test; pure/read; setter mutates]
	SsrEnabled: boolean
	-- How strongly screen-space reflections replace the probes' reflection, from 0 to 1. [All modes; Runtime|Test; pure/read; setter mutates]
	SsrIntensity: number
	-- How far a reflected ray travels, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	SsrMaxDistance: number
	-- The perceptual roughness above which only the probes reflect. [All modes; Runtime|Test; pure/read; setter mutates]
	SsrMaxRoughness: number
	-- How thick a surface is assumed behind its depth when a ray passes it, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	SsrThickness: number
	-- The tone mapping curve. [All modes; Runtime|Test; pure/read; setter mutates]
	Tonemap: Tonemapper
end

-- Hangs the body and another one on one rope over two fixed points, like a funicular's car and its counterweight or a block and tackle: the connected side's segment plus Ratio times this body's stays within MinLength and MaxLength.
declare extern type PulleyJoint with
	-- Where the rope holds this body, in this entity's space, in metres (its scale applies). [All modes; Runtime|Test; pure/read; setter mutates]
	Anchor: vector
	-- The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakForce: number
	-- Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made. [All modes; Runtime|Test; pure/read; setter mutates]
	Broken: boolean
	-- Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideConnected: boolean
	-- Where the rope holds the other body, in ConnectedBody's space, in metres (its scale applies); in world space when ConnectedBody is null. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedAnchor: vector
	-- The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedBody: Entity?
	-- The fixed point the other body's segment runs to, in this entity's space, in metres; fixed in the world where it stands when the joint is first made. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedFixedPoint: vector
	-- The fixed point this body's segment runs to, in this entity's space, in metres; fixed in the world where it stands when the joint is first made. [All modes; Runtime|Test; pure/read; setter mutates]
	FixedPoint: vector
	-- The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce. [All modes; Runtime|Test; pure/read]
	GetForce: (self: PulleyJoint) -> number
	-- The rope's length in metres after the last physics step: the connected side's segment plus Ratio times this body's. [All modes; Runtime|Test; pure/read]
	GetLength: (self: PulleyJoint) -> number
	-- The longest the rope's length gets, in metres; -1 is its length when the joint is first made. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxLength: number
	-- The shortest the rope's length gets, in metres; above a MaxLength that is not -1 the joint is invalid. [All modes; Runtime|Test; pure/read; setter mutates]
	MinLength: number
	-- The joint's solver position steps: 0 is the world's 2; more corrects its drift harder. [All modes; Runtime|Test; pure/read; setter mutates]
	PositionSteps: number
	-- How many times this body's segment counts in the length: 2 for a block and tackle on this side. [All modes; Runtime|Test; pure/read; setter mutates]
	Ratio: number
	-- The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints'). [All modes; Runtime|Test; pure/read; setter mutates]
	VelocitySteps: number
end

-- A local nonzero quaternion, stored as finite float x, y, z, w components. Angles are degrees.
declare extern type Quat with
	-- Returns the algebraic inverse, preserving reciprocal magnitude; an unrepresentable result is an error. [All modes; LoadTime|Runtime|Test; pure/read]
	Inverse: (self: Quat) -> Quat
	-- Returns a new unit quaternion with the same rotation. [All modes; LoadTime|Runtime|Test; pure/read]
	Normalized: (self: Quat) -> Quat
	-- Rotates a vector using the normalized quaternion; does not scale the vector. [All modes; LoadTime|Runtime|Test; pure/read]
	Rotate: (self: Quat, value: vector) -> vector
	-- Returns Z-X-Y Euler degrees with X in [-90, 90] and Y/Z in (-180, 180], matching the inspector. [All modes; LoadTime|Runtime|Test; pure/read]
	ToEuler: (self: Quat) -> vector
	-- Compares the four components exactly, like vector equality; q and -q are the same rotation but compare unequal. [All modes; LoadTime|Runtime|Test; pure/read]
	__eq: (self: Quat, other: Quat) -> boolean
	-- Composes quaternions (right operand applied first), or rotates a vector as Rotate does. [All modes; LoadTime|Runtime|Test; pure/read]
	function __mul(self, b: Quat): Quat
	function __mul(self, value: vector): vector
	-- The local w component; writes preserve a nonzero finite quaternion. [All modes; LoadTime|Runtime|Test; pure/read; local setter]
	w: number
	-- The local x component; writes preserve a nonzero finite quaternion. [All modes; LoadTime|Runtime|Test; pure/read; local setter]
	x: number
	-- The local y component; writes preserve a nonzero finite quaternion. [All modes; LoadTime|Runtime|Test; pure/read; local setter]
	y: number
	-- The local z component; writes preserve a nonzero finite quaternion. [All modes; LoadTime|Runtime|Test; pure/read; local setter]
	z: number
end

declare Quat: {
	-- Creates a unit rotation around a nonzero axis, normalizing its length. [All modes; LoadTime|Runtime|Test; pure/read]
	AngleAxis: (degrees: number, axis: vector) -> Quat,
	-- Creates a unit rotation from degrees, applying Z, then X, then Y, matching Transform.EulerAngles. [All modes; LoadTime|Runtime|Test; pure/read]
	FromEuler: (x: number, y: number, z: number) -> Quat,
	-- Creates the identity rotation (0, 0, 0, 1). [All modes; LoadTime|Runtime|Test; pure/read]
	Identity: () -> Quat,
	-- Points local -Z along forward and aligns +Y to projected up (default +Y). Zero or nearly parallel directions are errors. [All modes; LoadTime|Runtime|Test; pure/read]
	LookRotation: (forward: vector, up: vector?) -> Quat,
	-- Creates an unnormalized quaternion; at least one component must be nonzero. [All modes; LoadTime|Runtime|Test; pure/read]
	New: (x: number, y: number, z: number, w: number) -> Quat,
	-- Interpolates normalized rotations along the shortest arc, with t clamped to [0, 1]. [All modes; LoadTime|Runtime|Test; pure/read]
	Slerp: (a: Quat, b: Quat, t: number) -> Quat,
}

-- Couples a HingeJoint (the pinion) to a SliderJoint (the rack) so the rack travels MetresPerTurn for each turn of the pinion, carrying force both ways, like a sluice gate's hand wheel or a funicular's drum and car. Put it on its own entity, usually a child of the mechanism.
declare extern type RackAndPinionJoint with
	-- The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakForce: number
	-- Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made. [All modes; Runtime|Test; pure/read; setter mutates]
	Broken: boolean
	-- Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideConnected: boolean
	-- How far the rack is out of mesh after the last physics step, in metres: the pinion's turns times MetresPerTurn less the rack's travel, from where they meshed (0 in mesh). [All modes; Runtime|Test; pure/read]
	GetError: (self: RackAndPinionJoint) -> number
	-- The force the coupling applied along the rack over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce. [All modes; Runtime|Test; pure/read]
	GetForce: (self: RackAndPinionJoint) -> number
	-- The entity of the pinion's HingeJoint. [All modes; Runtime|Test; pure/read; setter mutates]
	Hinge: Entity?
	-- The rack's travel along its slider's Axis, in metres, for each turn of the pinion about its hinge's Axis: 2 pi R for a drum of radius R; negative turns it the other way. [All modes; Runtime|Test; pure/read; setter mutates]
	MetresPerTurn: number
	-- The joint's solver position steps: 0 is the world's 2; more corrects its drift harder. [All modes; Runtime|Test; pure/read; setter mutates]
	PositionSteps: number
	-- The entity of the rack's SliderJoint, on another body. [All modes; Runtime|Test; pure/read; setter mutates]
	Slider: Entity?
	-- The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints'). [All modes; Runtime|Test; pure/read; setter mutates]
	VelocitySteps: number
end

type EngineSignature_15_RandomGenerator_Choice = <T>(self: RandomGenerator, array: {T}) -> T
type EngineSignature_15_RandomGenerator_Shuffle = <T>(self: RandomGenerator, array: {T}) -> {T}
-- An independent value-owned seeded stream; its methods never change session randomness.
declare extern type RandomGenerator with
	-- Draws a boolean with the given probability, default one half. [All modes; Runtime|Test; pure/read]
	Bool: (self: RandomGenerator, probability: number?) -> boolean
	-- Chooses from a nonempty dense array using only this stream. [All modes; Runtime|Test; pure/read]
	Choice: EngineSignature_15_RandomGenerator_Choice
	-- Draws an inclusive bounded integer from this stream. [All modes; Runtime|Test; pure/read]
	Integer: (self: RandomGenerator, min: number, max: number) -> number
	-- Draws in [min,max); no arguments means [0,1), one means [0,max). [All modes; Runtime|Test; pure/read]
	Number: (self: RandomGenerator, min: number?, max: number?) -> number
	-- Reseeds this local generator with a nonnegative exact integer. [All modes; Runtime|Test; pure/read]
	Seed: (self: RandomGenerator, seed: number) -> ()
	-- Shuffles a mutable dense array in place using only this stream. [All modes; Runtime|Test; pure/read]
	Shuffle: EngineSignature_15_RandomGenerator_Shuffle
	-- Draws a uniform direction from this stream with deterministic trigonometry. [All modes; Runtime|Test; pure/read]
	UnitVector: (self: RandomGenerator) -> vector
end

-- A baked reflection of the probe's surroundings that glossy surfaces inside its box reflect instead of the Environment; lighting.bake bakes it.
declare extern type ReflectionProbe with
	-- The distance inside the box's faces over which its reflection fades to the Environment's, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	BlendDistance: number
	-- Whether reflections are corrected for the box (parallax-corrected), so a room's reflection lines up with its walls. [All modes; Runtime|Test; pure/read; setter mutates]
	BoxProjection: boolean
	-- The baked reflection, an Environment that lighting.bake writes beside the scene and assigns; null (not baked) reflects nothing. [All modes; Runtime|Test; pure/read; setter mutates]
	Data: AssetRef?
	-- The unitless strength of the reflection. [All modes; Runtime|Test; pure/read; setter mutates]
	Intensity: number
	-- The bake's capture cube face, in texels: a power of two. [All modes; Runtime|Test; pure/read; setter mutates]
	Resolution: number
	-- The box whose surfaces reflect the probe, in metres, centred on the entity in its local axes. [All modes; Runtime|Test; pure/read; setter mutates]
	Size: vector
end

-- How far and in which level of detail the MeshRenderer on this entity draws: a cull distance, a bias on its mesh's level switches, the shadow's coarser level and the width of the cross-fades. A MeshRenderer without one takes the defaults.
declare extern type RenderDistance with
	-- Beyond this distance from a view's camera, in metres, the mesh draws and casts nothing in that view, fading out across the last FadeWidth of it; 0 takes the mesh's own draw distance (its import setting CullDistance), and 0 on both leaves only the camera's FarClip. [All modes; Runtime|Test; pure/read; setter mutates]
	CullDistance: number
	-- The band around each level switch, and before CullDistance, as a share of the switch size or the distance, across which two levels cross-fade by dither (or the last fades out); 0 switches sharply. [All modes; Runtime|Test; pure/read; setter mutates]
	FadeWidth: number
	-- Multiplies the mesh's screen size before its levels' switch sizes compare it: 2 keeps each finer level until half its switch size, 0.5 switches to coarser levels twice as early. [All modes; Runtime|Test; pure/read; setter mutates]
	LodBias: number
	-- How many levels coarser than its view's level the mesh's shadow draws, clamped to its last level; 0 casts from the drawn level. [All modes; Runtime|Test; pure/read; setter mutates]
	ShadowLodOffset: number
end

-- The render layer the entity and its descendants down to the next RenderLayer draw in.
declare extern type RenderLayer with
	-- A name of the project's RenderLayers; a camera draws the entity only when its CameraLayers name it, and an undeclared name draws in Default (RENDER_LAYER_UNKNOWN). A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Layer: string
end

-- Simulates the entity with Jolt physics.
declare extern type RigidBody with
	-- Apply an angular impulse to a Dynamic body. [All modes; Runtime|Test; mutates]
	AddAngularImpulse: (self: RigidBody, impulse: vector) -> ()
	-- Apply force to a Dynamic body. [All modes; Runtime|Test; mutates]
	AddForce: (self: RigidBody, force: vector) -> ()
	-- Apply force at a world position to a Dynamic body. [All modes; Runtime|Test; mutates]
	AddForceAtPosition: (self: RigidBody, force: vector, position: vector) -> ()
	-- Apply an impulse to a Dynamic body. [All modes; Runtime|Test; mutates]
	AddImpulse: (self: RigidBody, impulse: vector) -> ()
	-- Apply torque to a Dynamic body. [All modes; Runtime|Test; mutates]
	AddTorque: (self: RigidBody, torque: vector) -> ()
	-- Whether the body may sleep when it comes to rest. [All modes; Runtime|Test; pure/read; setter mutates]
	AllowSleeping: boolean
	-- How quickly angular velocity decays, per second. [All modes; Runtime|Test; pure/read; setter mutates]
	AngularDamping: number
	-- Removes ghost collisions with internal edges of compound shapes; set it on rolling bodies. [All modes; Runtime|Test; pure/read; setter mutates]
	EnhancedInternalEdgeRemoval: boolean
	-- The friction coefficient of the body's colliders; a ColliderSurface replaces it for the colliders on its entity. A contact uses the geometric mean of its two sides' values, so 0 removes friction from every contact of those colliders. [All modes; Runtime|Test; pure/read; setter mutates]
	Friction: number
	-- Read the body's current angular velocity in radians per second: a Dynamic body's as the last physics step left it, or as SetAngularVelocity or AddAngularImpulse has changed it since, at once; a Kinematic body's that of its last sweep, following a MoveKinematic as GetLinearVelocity's does. [All modes; Runtime|Test; pure/read]
	GetAngularVelocity: (self: RigidBody) -> vector
	-- Read the body's current linear velocity. A Dynamic body's is the one the last physics step left, or the one SetLinearVelocity or AddImpulse has given it since, at once. A Kinematic body's is that of its last sweep to its Transform's pose, so a MoveKinematic shows here only once the next physics pre-step has swept the body: the fixed step that called it (OnFixedUpdate, tasks, test cases) still reads the previous sweep's. [All modes; Runtime|Test; pure/read]
	GetLinearVelocity: (self: RigidBody) -> vector
	-- The multiplier of the project's gravity for this body (0 floats). [All modes; Runtime|Test; pure/read; setter mutates]
	GravityFactor: number
	-- The world-space angular velocity the body starts with, in radians per second. [All modes; Runtime|Test; pure/read; setter mutates]
	InitialAngularVelocity: vector
	-- The world-space velocity the body starts with, in metres per second. [All modes; Runtime|Test; pure/read; setter mutates]
	InitialLinearVelocity: vector
	-- Whether the body is sleeping. [All modes; Runtime|Test; pure/read]
	IsSleeping: (self: RigidBody) -> boolean
	-- Physics layer name from project settings. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Layer: string
	-- How quickly linear velocity decays, per second. [All modes; Runtime|Test; pure/read; setter mutates]
	LinearDamping: number
	-- Per world axis: whether the body cannot rotate about it. [All modes; Runtime|Test; pure/read; setter mutates]
	LockRotation: {boolean}
	-- Per world axis: whether the body cannot move along it. [All modes; Runtime|Test; pure/read; setter mutates]
	LockTranslation: {boolean}
	-- Mass in kilograms (Dynamic only). [All modes; Runtime|Test; pure/read; setter mutates]
	Mass: number
	-- The angular speed the body is clamped to, in radians per second; raise it for fast rolling balls. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxAngularVelocity: number
	-- The speed the body is clamped to, in metres per second. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxLinearVelocity: number
	-- Discrete or continuous (LinearCast) collision detection. [All modes; Runtime|Test; pure/read; setter mutates]
	MotionQuality: MotionQuality
	-- Set a Kinematic target: the entity's world pose changes at once, and the next physics pre-step (the same tick's when called from OnFixedUpdate, a task or a test case) sweeps the body there in one fixed step, with the velocities that take it there. [All modes; Runtime|Test; mutates]
	MoveKinematic: (self: RigidBody, position: vector, rotation: Quat) -> ()
	-- The bounciness of the body's colliders, from no bounce (0) to a perfectly elastic bounce (1); a ColliderSurface replaces it for the colliders on its entity. A contact uses the larger of its two sides' values, so 1 on a ball makes it bounce elastically off every surface. [All modes; Runtime|Test; pure/read; setter mutates]
	Restitution: number
	-- Set a Dynamic body's angular velocity. [All modes; Runtime|Test; mutates]
	SetAngularVelocity: (self: RigidBody, velocity: vector) -> ()
	-- Set a Dynamic body's linear velocity. [All modes; Runtime|Test; mutates]
	SetLinearVelocity: (self: RigidBody, velocity: vector) -> ()
	-- Place a body immediately, preserving velocity and resetting interpolation. [All modes; Runtime|Test; mutates]
	Teleport: (self: RigidBody, position: vector, rotation: Quat?) -> ()
	-- Static never moves; Kinematic is moved by script; Dynamic is simulated. [All modes; Runtime|Test; pure/read; setter mutates]
	Type: BodyType
	-- Wake a sleeping body. [All modes; Runtime|Test; mutates]
	WakeUp: (self: RigidBody) -> ()
end

-- Simulates the entity in the 2D world: moves along world X and Y and rotates about world Z.
declare extern type RigidBody2D with
	-- Apply an angular impulse about +Z to a Dynamic 2D body. [All modes; Runtime|Test; mutates]
	AddAngularImpulse: (self: RigidBody2D, impulse: number) -> ()
	-- Apply a force in the XY plane to a Dynamic 2D body. [All modes; Runtime|Test; mutates]
	AddForce: (self: RigidBody2D, force: vector) -> ()
	-- Apply a force in the XY plane at a world position of the plane to a Dynamic 2D body. [All modes; Runtime|Test; mutates]
	AddForceAtPosition: (self: RigidBody2D, force: vector, position: vector) -> ()
	-- Apply an impulse in the XY plane to a Dynamic 2D body. [All modes; Runtime|Test; mutates]
	AddImpulse: (self: RigidBody2D, impulse: vector) -> ()
	-- Apply a torque about +Z, in newton metres, to a Dynamic 2D body. [All modes; Runtime|Test; mutates]
	AddTorque: (self: RigidBody2D, torque: number) -> ()
	-- Whether the body may sleep when it comes to rest. [All modes; Runtime|Test; pure/read; setter mutates]
	AllowSleeping: boolean
	-- How quickly angular velocity decays, per second. [All modes; Runtime|Test; pure/read; setter mutates]
	AngularDamping: number
	-- Removes ghost collisions with internal edges of compound shapes; set it on bodies that roll or slide across tiles. [All modes; Runtime|Test; pure/read; setter mutates]
	EnhancedInternalEdgeRemoval: boolean
	-- Whether a Dynamic body is kept from rotating. [All modes; Runtime|Test; pure/read; setter mutates]
	FixedRotation: boolean
	-- The friction coefficient of the body's surfaces; a contact uses the geometric mean of both bodies' values. [All modes; Runtime|Test; pure/read; setter mutates]
	Friction: number
	-- Read the 2D body's current angular velocity about +Z in radians per second: a Dynamic body's as the last 2D physics step left it, or as SetAngularVelocity or AddAngularImpulse has changed it since, at once; a Kinematic body's that of its last sweep, following a MoveKinematic as GetLinearVelocity's does. [All modes; Runtime|Test; pure/read]
	GetAngularVelocity: (self: RigidBody2D) -> number
	-- Read the 2D body's current linear velocity in the XY plane (Z is 0). A Dynamic body's is the one the last 2D physics step left, or the one SetLinearVelocity or AddImpulse has given it since, at once. A Kinematic body's is that of its last sweep to its Transform's planar pose, so a MoveKinematic shows here only once the next 2D physics pre-step has swept the body: the fixed step that called it (OnFixedUpdate, tasks, test cases) still reads the previous sweep's. [All modes; Runtime|Test; pure/read]
	GetLinearVelocity: (self: RigidBody2D) -> vector
	-- The multiplier of the project's 2D gravity for this body (0 floats). [All modes; Runtime|Test; pure/read; setter mutates]
	GravityFactor: number
	-- The angular velocity about world Z the body starts with, in radians per second, counter-clockwise seen from +Z. [All modes; Runtime|Test; pure/read; setter mutates]
	InitialAngularVelocity: number
	-- The velocity along world X and Y the body starts with, in metres per second. [All modes; Runtime|Test; pure/read; setter mutates]
	InitialLinearVelocity: vector
	-- Whether the 2D body is sleeping. [All modes; Runtime|Test; pure/read]
	IsSleeping: (self: RigidBody2D) -> boolean
	-- Physics layer name from project settings (the 3D world's layers). A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Layer: string
	-- How quickly linear velocity decays, per second. [All modes; Runtime|Test; pure/read; setter mutates]
	LinearDamping: number
	-- Mass in kilograms (Dynamic only). [All modes; Runtime|Test; pure/read; setter mutates]
	Mass: number
	-- The angular speed the body is clamped to, in radians per second. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxAngularVelocity: number
	-- The speed the body is clamped to, in metres per second. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxLinearVelocity: number
	-- Discrete or continuous (LinearCast) collision detection. [All modes; Runtime|Test; pure/read; setter mutates]
	MotionQuality: MotionQuality
	-- Set a Kinematic 2D target in the plane, the angle in degrees about +Z: the entity's world pose changes at once (it keeps its Z), and the next 2D physics pre-step (the same tick's when called from OnFixedUpdate, a task, a test case or a 3D physics callback) sweeps the body there in one fixed step, with the velocities that take it there. [All modes; Runtime|Test; mutates]
	MoveKinematic: (self: RigidBody2D, position: vector, angle: number) -> ()
	-- Bounciness, from no bounce (0) to a perfectly elastic bounce (1); a contact uses the larger of both bodies' values. [All modes; Runtime|Test; pure/read; setter mutates]
	Restitution: number
	-- Set a Dynamic 2D body's angular velocity about +Z in radians per second. [All modes; Runtime|Test; mutates]
	SetAngularVelocity: (self: RigidBody2D, velocity: number) -> ()
	-- Set a Dynamic 2D body's linear velocity from the vector's X and Y. [All modes; Runtime|Test; mutates]
	SetLinearVelocity: (self: RigidBody2D, velocity: vector) -> ()
	-- Place a 2D body at once in the plane (the entity keeps its Z), the angle in degrees about +Z kept when omitted, preserving velocity and resetting interpolation. [All modes; Runtime|Test; mutates]
	Teleport: (self: RigidBody2D, position: vector, angle: number?) -> ()
	-- Static never moves; Kinematic is moved by script; Dynamic is simulated. [All modes; Runtime|Test; pure/read; setter mutates]
	Type: BodyType
	-- Wake a sleeping 2D body. [All modes; Runtime|Test; mutates]
	WakeUp: (self: RigidBody2D) -> ()
end

-- A cable from a point of the body of the RigidBody at or above the entity (the hoist's sheave) to a point of another body or of the world, or hanging free: it sags and swings, stretches under load, winds on a winch, rests on, slides over and wraps round bodies, terrains and other ropes with friction, and lets go of its connected end above its BreakForce.
declare extern type Rope with
	-- The rope's start in this entity's space, in metres (its scale applies): the hoist's sheave. [All modes; Runtime|Test; pure/read; setter mutates]
	Anchor: vector
	-- Whether the end is held (by ConnectedBody or at the world point); false lets it hang free. Attaching a rope shorter than the path between its ends lengthens Length to the path (at most MaxLength), so attaching never yanks. [All modes; Runtime|Test; pure/read; setter mutates]
	Attached: boolean
	-- How much the cable resists bending, from limp (0) to stiff (1). [All modes; Runtime|Test; pure/read; setter mutates]
	BendStiffness: number
	-- The span tension, in newtons, above which the rope lets go of its connected end (OnRopeBreak); 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakForce: number
	-- Whether the rope has let go of its end: the physics sets it when the rope breaks; writing false attaches it again (lengthened to the path when shorter), writing true lets go without OnRopeBreak. [All modes; Runtime|Test; pure/read; setter mutates]
	Broken: boolean
	-- Whether the cable rests on, slides over and wraps round bodies and terrains. [All modes; Runtime|Test; pure/read; setter mutates]
	Collide: boolean
	-- Whether the two end bodies still collide with each other (a load hits its aircraft); false keeps them apart, as a joint's CollideConnected does. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideConnected: boolean
	-- Whether the cable meets other ropes and itself; false lets it pass through them. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideRopes: boolean
	-- Physics layer name from project settings, of the cable's contacts. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	CollisionLayer: string
	-- The rope's end in ConnectedBody's space, in metres (its scale applies); in world space when ConnectedBody is null. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedAnchor: vector
	-- The entity whose body holds the rope's end: the body of the RigidBody at or above it, else the whole static body its own colliders belong to; null holds the end at the world point ConnectedAnchor. An entity that leaves play frees the end, and its return attaches it again. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedBody: Entity?
	-- The damping ratio of the stretch and of the taut cable's ringing: 0 rings, 1 is critically damped. [All modes; Runtime|Test; pure/read; setter mutates]
	Damping: number
	-- The cable's cross-flow drag coefficient against the air (the scene's Wind), which damps its swing and blows it sideways. [All modes; Runtime|Test; pure/read; setter mutates]
	DragCoefficient: number
	-- The cable's friction, combined as sqrt(f1 f2) with a surface's at its contacts and wraps: a wrap holds until its sides' tensions part by e^(mu theta) (a capstan), then slips. [All modes; Runtime|Test; pure/read; setter mutates]
	Friction: number
	-- Where the cable touched colliders and other ropes in the last physics step, from its start to its end. [All modes; Runtime|Test; pure/read]
	GetContacts: (self: Rope) -> {RopeContact}
	-- The force the rope pulls its end's body with after the last physics step, in newtons (world space). [All modes; Runtime|Test; pure/read]
	GetEndForce: (self: Rope) -> vector
	-- The rope's end in world space after the last physics step: the hook on ConnectedBody, the world point, or the free end. [All modes; Runtime|Test; pure/read]
	GetEndPosition: (self: Rope) -> vector
	-- The velocity of the rope's end in metres per second after the last physics step. [All modes; Runtime|Test; pure/read]
	GetEndVelocity: (self: Rope) -> vector
	-- The length of the path the load hangs on after the last physics step, in metres, along its wraps (the stretched length of a taut rope); the cable's length while the end hangs free. Length is the unstretched length the winch sets. [All modes; Runtime|Test; pure/read]
	GetPathLength: (self: Rope) -> number
	-- The cable's points in world space after the last physics step, from its start to its end. [All modes; Runtime|Test; pure/read]
	GetPoints: (self: Rope) -> {vector}
	-- The force the rope pulls its start's body with after the last physics step, in newtons (world space): the load's pull and the cable's weight and drag. [All modes; Runtime|Test; pure/read]
	GetStartForce: (self: Rope) -> vector
	-- The rope's start in world space after the last physics step (the sheave on its body). [All modes; Runtime|Test; pure/read]
	GetStartPosition: (self: Rope) -> vector
	-- The velocity of the rope's start in metres per second after the last physics step. [All modes; Runtime|Test; pure/read]
	GetStartVelocity: (self: Rope) -> vector
	-- The tension at the rope's start after the last physics step, in newtons: the load's pull along the cable and the cable's own weight (what a hoist's drum feels, and what WinchMaxForce compares); 0 while the rope is slack or its end hangs free. [All modes; Runtime|Test; pure/read]
	GetTension: (self: Rope) -> number
	-- The winch's speed after the last physics step, in metres per second (positive paying out): it ramps toward WinchSpeed and is 0 at a stop or while stalled. [All modes; Runtime|Test; pure/read]
	GetWinchSpeed: (self: Rope) -> number
	-- Whether the cable touched a collider or another rope in the last physics step. [All modes; Runtime|Test; pure/read]
	IsTouching: (self: Rope) -> boolean
	-- The unstretched length now, in metres, within [MinLength, MaxLength]; the winch writes it each tick as it pays out or reels in. [All modes; Runtime|Test; pure/read; setter mutates]
	Length: number
	-- The cable's mass per metre, in kilograms: its weight sags it and pulls on its ends. [All modes; Runtime|Test; pure/read; setter mutates]
	MassPerMetre: number
	-- The longest the winch pays the rope out to (the drum's capacity), in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxLength: number
	-- The shortest the winch reels the rope in to (the drum's stop), in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	MinLength: number
	-- The load path's position solver iterations; 0 uses the world's (2). [All modes; Runtime|Test; pure/read; setter mutates]
	PositionSteps: number
	-- The cable's radius, in metres: its contact radius and the drawn tube's. [All modes; Runtime|Test; pure/read; setter mutates]
	Radius: number
	-- The spacing of the cable's points, in metres; a cable longer than 256 of them spaces them further apart. [All modes; Runtime|Test; pure/read; setter mutates]
	SegmentLength: number
	-- The cable's axial stiffness EA, in newtons: a span of length L under tension T stretches by T L / EA (steel cable about 1e7, rope about 1e5). [All modes; Runtime|Test; pure/read; setter mutates]
	Stiffness: number
	-- The load path's velocity solver iterations; 0 uses the world's (10). Raise it for a heavy load on a light hook. [All modes; Runtime|Test; pure/read; setter mutates]
	VelocitySteps: number
	-- How fast the winch's speed ramps toward WinchSpeed, in metres per second squared. [All modes; Runtime|Test; pure/read; setter mutates]
	WinchAcceleration: number
	-- The start's tension, in newtons, above which reeling in stalls (the hoist jams) until the load lightens; 0 never stalls. [All modes; Runtime|Test; pure/read; setter mutates]
	WinchMaxForce: number
	-- The speed the winch runs at, in metres per second: positive pays out, negative reels in, 0 holds; it ramps to it at WinchAcceleration and stops at MinLength and MaxLength. [All modes; Runtime|Test; pure/read; setter mutates]
	WinchSpeed: number
end

-- Draws the entity's Rope as a lit, shadowed tube of the rope's Radius along its cable, smooth between physics steps, and never narrower on screen than MinScreenWidth pixels, so a thin cable stays visible far away. Presentation only.
declare extern type RopeRenderer with
	-- Whether the tube casts shadows (as wide as it is drawn). [All modes; Runtime|Test; pure/read; setter mutates]
	CastShadows: boolean
	-- The tube's material; null uses the Default material. [All modes; Runtime|Test; pure/read; setter mutates]
	Material: AssetRef?
	-- The narrowest the tube is drawn on screen, in pixels: farther away it widens past its Radius to keep this width; 0 draws the Radius alone. Presentation only. [All modes; Runtime|Test; pure/read; setter mutates]
	MinScreenWidth: number
	-- Whether the tube receives shadows. [All modes; Runtime|Test; pure/read; setter mutates]
	ReceiveShadows: boolean
end

-- Attaches Behaviour scripts to the entity, an ordered list of slots.
declare extern type Script with
	-- The behaviours of the entity, in slot order; each slot is its own instance. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Scripts: {{Script: AssetRef?, Fields: {[string]: any}, ExecutionOrder: number}}
end

-- Joins the body with each of its three translations and three rotations free, limited or fixed, each with its own motor, like a drawer, a crane's trolley or a shock absorber. Its axes are the entity's X (the twist axis), Y and Z.
declare extern type SixDofJoint with
	-- The joint's point in this entity's space, in metres (its scale applies). [All modes; Runtime|Test; pure/read; setter mutates]
	Anchor: vector
	-- The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakForce: number
	-- The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakTorque: number
	-- Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made. [All modes; Runtime|Test; pure/read; setter mutates]
	Broken: boolean
	-- Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideConnected: boolean
	-- The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedBody: Entity?
	-- The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce. [All modes; Runtime|Test; pure/read]
	GetForce: (self: SixDofJoint) -> number
	-- The joint's rotation in degrees from the pose it was made in, after the last physics step: its twist about X and its swing about Y and Z. [All modes; Runtime|Test; pure/read]
	GetRotation: (self: SixDofJoint) -> vector
	-- The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque. [All modes; Runtime|Test; pure/read]
	GetTorque: (self: SixDofJoint) -> number
	-- The joint's translation in metres along its X, Y and Z axes from the pose it was made in, after the last physics step. [All modes; Runtime|Test; pure/read]
	GetTranslation: (self: SixDofJoint) -> vector
	-- The damping ratio of the Position motor's spring: 0 oscillates, 1 is critically damped. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorDamping: number
	-- The frequency of the spring a Position motor drives with, in hertz: higher is stiffer (2 Hz is Jolt's default). [All modes; Runtime|Test; pure/read; setter mutates]
	MotorFrequency: number
	-- The most force each translation motor applies, in newtons. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorMaxForce: number
	-- The most torque each rotation motor applies, in newton metres. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorMaxTorque: number
	-- The joint's solver position steps: 0 is the world's 2; more corrects its drift harder. [All modes; Runtime|Test; pure/read; setter mutates]
	PositionSteps: number
	-- Rotation about the entity's X axis (the twist). [All modes; Runtime|Test; pure/read; setter mutates]
	RotationX: {Mode: SixDofAxisMode, LowerAngle: number, UpperAngle: number, MaxFriction: number, Motor: JointMotorMode, MotorDirection: JointMotorDirection, MotorTargetVelocity: number, MotorTargetAngle: number}
	-- Rotation about the entity's Y axis. [All modes; Runtime|Test; pure/read; setter mutates]
	RotationY: {Mode: SixDofAxisMode, LowerAngle: number, UpperAngle: number, MaxFriction: number, Motor: JointMotorMode, MotorDirection: JointMotorDirection, MotorTargetVelocity: number, MotorTargetAngle: number}
	-- Rotation about the entity's Z axis. [All modes; Runtime|Test; pure/read; setter mutates]
	RotationZ: {Mode: SixDofAxisMode, LowerAngle: number, UpperAngle: number, MaxFriction: number, Motor: JointMotorMode, MotorDirection: JointMotorDirection, MotorTargetVelocity: number, MotorTargetAngle: number}
	-- How the Y and Z rotation limits combine: an elliptic Cone (symmetric) or a Pyramid. [All modes; Runtime|Test; pure/read; setter mutates]
	SwingType: JointSwingType
	-- Translation along the entity's X axis. [All modes; Runtime|Test; pure/read; setter mutates]
	TranslationX: {Mode: SixDofAxisMode, LowerLimit: number, UpperLimit: number, LimitFrequency: number, LimitDamping: number, MaxFriction: number, Motor: JointMotorMode, MotorDirection: JointMotorDirection, MotorTargetVelocity: number, MotorTargetPosition: number}
	-- Translation along the entity's Y axis. [All modes; Runtime|Test; pure/read; setter mutates]
	TranslationY: {Mode: SixDofAxisMode, LowerLimit: number, UpperLimit: number, LimitFrequency: number, LimitDamping: number, MaxFriction: number, Motor: JointMotorMode, MotorDirection: JointMotorDirection, MotorTargetVelocity: number, MotorTargetPosition: number}
	-- Translation along the entity's Z axis. [All modes; Runtime|Test; pure/read; setter mutates]
	TranslationZ: {Mode: SixDofAxisMode, LowerLimit: number, UpperLimit: number, LimitFrequency: number, LimitDamping: number, MaxFriction: number, Motor: JointMotorMode, MotorDirection: JointMotorDirection, MotorTargetVelocity: number, MotorTargetPosition: number}
	-- The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints'). [All modes; Runtime|Test; pure/read; setter mutates]
	VelocitySteps: number
end

-- Deforms the entity's MeshRenderer mesh: its skin follows the nearest Animator on the entity or above it, and its morph targets take weights.
declare extern type SkinnedMesh with
	-- One weight in [-1, 1] per morph target of the mesh, in order; a missing weight is the target's default, and an animated weight overrides it. [All modes; Runtime|Test; pure/read; setter mutates]
	MorphWeights: {number}
	-- Set the weight of the mesh's morph target named target, growing MorphWeights with the targets' default weights; an error names the target when the mesh has no such target, and a weight outside [-1, 1] raises one. [All modes; Runtime|Test; mutates]
	SetMorphWeight: (self: SkinnedMesh, target: string, weight: number) -> ()
end

-- The scene's procedural sky (one per scene): an atmosphere lit by its Sun light, with the sun's disc, a moon, stars and a cloud layer; it lights the scene in the Environment's place.
declare extern type Sky with
	-- How fast the cloud layer drifts, in metres per second of simulation time along world X and Z. [All modes; Runtime|Test; pure/read; setter mutates]
	CloudSpeed: vector
	-- The cloud layer's coverage, from 0 (none) to 1 (all); the layer casts no shadows. [All modes; Runtime|Test; pure/read; setter mutates]
	Clouds: number
	-- Whether the Sun's and the Moon light's rendered colours take the atmosphere's transmittance (reddening at dusk, dark below the horizon; the moon's also its illuminated fraction). The components keep their authored Color, which scripts read. [All modes; Runtime|Test; pure/read; setter mutates]
	DriveLights: boolean
	-- The linear albedo of the atmosphere's ground, which brightens the sky above it. [All modes; Runtime|Test; pure/read; setter mutates]
	GroundAlbedo: Color
	-- The density of the atmosphere's aerosols, a multiple of a clear day's (1). [All modes; Runtime|Test; pure/read; setter mutates]
	Haze: number
	-- The unitless strength of the sky's radiance and of the image-based light it gives. [All modes; Runtime|Test; pure/read; setter mutates]
	Intensity: number
	-- The elevation of the celestial pole above the northern horizon, in degrees: the stars turn about it with the Sun. [All modes; Runtime|Test; pure/read; setter mutates]
	Latitude: number
	-- The moon: an entity turned as a DirectionalLight is, the moon toward its local +Z, normally a dim DirectionalLight (the moonlight), which owns the shadow cascades while the Sun is below the horizon; its phase follows its angle from the Sun. Null: no moon. [All modes; Runtime|Test; pure/read; setter mutates]
	Moon: Entity?
	-- The angular diameter of the moon's disc, in degrees. [All modes; Runtime|Test; pure/read; setter mutates]
	MoonSize: number
	-- The direction of north, in degrees about +Y from -Z (counter-clockwise seen from above). [All modes; Runtime|Test; pure/read; setter mutates]
	NorthAngle: number
	-- How far the sky turns toward a grey overcast, from 0 (clear) to 1 (a storm's); it dims the sun's and the moon's discs and, with DriveLights, the sun. [All modes; Runtime|Test; pure/read; setter mutates]
	Overcast: number
	-- The brightness of the stars, faded by the sky's own brightness; 0 draws none. [All modes; Runtime|Test; pure/read; setter mutates]
	Stars: number
	-- The sun: an entity with a DirectionalLight, whose direction, Color and Intensity light the atmosphere; null takes the scene's first DirectionalLight. It owns the fog's glow, and the shadow cascades while it is above the horizon. [All modes; Runtime|Test; pure/read; setter mutates]
	Sun: Entity?
	-- The brightness of the sun's disc, a multiple of its physical radiance (1: the Sun light's illuminance over the disc); its size is the Sun light's LightAngle; 0 draws no disc. [All modes; Runtime|Test; pure/read; setter mutates]
	SunDisc: number
end

-- Joins the body of the RigidBody at or above the entity to another body or the world so it only moves along an axis without turning, like a piston or a rail, with optional limits, motor and breaking.
declare extern type SliderJoint with
	-- The joint's point in this entity's space, in metres (its scale applies). [All modes; Runtime|Test; pure/read; setter mutates]
	Anchor: vector
	-- The axis the body moves along, in this entity's space; positive positions move it along the axis. Normalized when used; a zero axis makes the joint invalid. [All modes; Runtime|Test; pure/read; setter mutates]
	Axis: vector
	-- The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakForce: number
	-- The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakTorque: number
	-- Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made. [All modes; Runtime|Test; pure/read; setter mutates]
	Broken: boolean
	-- Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideConnected: boolean
	-- The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedBody: Entity?
	-- The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce. [All modes; Runtime|Test; pure/read]
	GetForce: (self: SliderJoint) -> number
	-- The slider's position in metres along Axis from the pose it was made in, after the last physics step. [All modes; Runtime|Test; pure/read]
	GetPosition: (self: SliderJoint) -> number
	-- The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque. [All modes; Runtime|Test; pure/read]
	GetTorque: (self: SliderJoint) -> number
	-- The damping ratio of the limits' spring: 0 oscillates, 1 is critically damped. [All modes; Runtime|Test; pure/read; setter mutates]
	LimitDamping: number
	-- The frequency of the spring that softens the limits, in hertz: 0 holds them rigidly; above 0 the joint gives past a limit and springs back, and equal limits hold it to that pose like a spring. [All modes; Runtime|Test; pure/read; setter mutates]
	LimitFrequency: number
	-- The smallest position, in metres from the authored pose, while UseLimits holds. [All modes; Runtime|Test; pure/read; setter mutates]
	LowerLimit: number
	-- The friction force, in newtons, that resists sliding while the motor is Off. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxFrictionForce: number
	-- What the motor does: Off, drive to a target velocity, or drive to a target through a spring. [All modes; Runtime|Test; pure/read; setter mutates]
	Motor: JointMotorMode
	-- The damping ratio of the Position motor's spring: 0 oscillates, 1 is critically damped. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorDamping: number
	-- Which way the motor may push: Both, or only the Positive or Negative way, so it drives the joint one way and lets it go the other. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorDirection: JointMotorDirection
	-- The frequency of the spring a Position motor drives with, in hertz: higher is stiffer (2 Hz is Jolt's default). [All modes; Runtime|Test; pure/read; setter mutates]
	MotorFrequency: number
	-- The most force the motor applies, in newtons. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorMaxForce: number
	-- The position a Position motor drives to, in metres from the authored pose; clamped to the limits while UseLimits holds. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorTargetPosition: number
	-- The velocity a Velocity motor drives to, in metres per second. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorTargetVelocity: number
	-- The joint's solver position steps: 0 is the world's 2; more corrects its drift harder. [All modes; Runtime|Test; pure/read; setter mutates]
	PositionSteps: number
	-- The largest position, in metres from the authored pose, while UseLimits holds; equal limits without a LimitFrequency make the joint invalid (use a FixedJoint). [All modes; Runtime|Test; pure/read; setter mutates]
	UpperLimit: number
	-- Whether the position stays between LowerLimit and UpperLimit. [All modes; Runtime|Test; pure/read; setter mutates]
	UseLimits: boolean
	-- The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints'). [All modes; Runtime|Test; pure/read; setter mutates]
	VelocitySteps: number
end

-- A sphere-shaped collider in the entity's space.
declare extern type SphereCollider with
	-- Whether the collider only detects overlaps instead of colliding. [All modes; Runtime|Test; pure/read; setter mutates]
	IsTrigger: boolean
	-- The sphere centre relative to the entity, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	Offset: vector
	-- The sphere radius, in metres; at least 1 mm. [All modes; Runtime|Test; pure/read; setter mutates]
	Radius: number
end

-- A cone of light shining down the entity's local -Z axis.
declare extern type SpotLight with
	-- Whether the light casts soft shadows (shadow atlas budget applies). [All modes; Runtime|Test; pure/read; setter mutates]
	CastShadows: boolean
	-- The linear light colour. [All modes; Runtime|Test; pure/read; setter mutates]
	Color: Color
	-- The angle from the axis inside which the light is at full strength, in degrees; below OuterConeAngle. [All modes; Runtime|Test; pure/read; setter mutates]
	InnerConeAngle: number
	-- The unitless brightness multiplied with Color. [All modes; Runtime|Test; pure/read; setter mutates]
	Intensity: number
	-- The angle from the axis at which the light fades to zero, in degrees. [All modes; Runtime|Test; pure/read; setter mutates]
	OuterConeAngle: number
	-- The distance at which the light's falloff reaches zero, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	Range: number
	-- The radius of the emitting disc, in metres; widens highlights and shadow penumbrae. [All modes; Runtime|Test; pure/read; setter mutates]
	SourceRadius: number
end

-- Plays a clip of the SpriteRenderer's sprite sheet, one step per clip frame for its ticks, driven by the fixed step.
declare extern type SpriteAnimator with
	-- The name of the sheet's clip to play; empty plays nothing. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Clip: string
	-- Play the sheet's clip named clip from its first step, which shows at the next fixed step's SpriteAnimation phase. [All modes; Runtime|Test; mutates]
	Play: (self: SpriteAnimator, clip: string) -> ()
	-- Whether the clip advances each fixed step; a clip without Loop clears it after its last step and holds its last frame. [All modes; Runtime|Test; pure/read; setter mutates]
	Playing: boolean
	-- The index of the clip step shown. [All modes; Runtime|Test; pure/read; setter mutates]
	Step: number
	-- How many fixed steps the current clip step has been shown. [All modes; Runtime|Test; pure/read; setter mutates]
	StepTicks: number
	-- Stop advancing the clip; the frame shown stays. [All modes; Runtime|Test; mutates]
	Stop: (self: SpriteAnimator) -> ()
end

-- Draws a sprite: a sprite sheet frame or a texture in the entity's XY plane.
declare extern type SpriteRenderer with
	-- The linear colour every texel is multiplied with, with opacity in the fourth component. [All modes; Runtime|Test; pure/read; setter mutates]
	Color: Color
	-- Whether the image is mirrored left to right about its pivot. [All modes; Runtime|Test; pure/read; setter mutates]
	FlipX: boolean
	-- Whether the image is mirrored top to bottom about its pivot. [All modes; Runtime|Test; pure/read; setter mutates]
	FlipY: boolean
	-- The index of the sheet's frame to draw; an index the sheet lacks draws nothing (SPRITE_FRAME_OUT_OF_RANGE). [All modes; Runtime|Test; pure/read; setter mutates]
	Frame: number
	-- Whether 2D lights light the sprite; an unlit sprite keeps its texels unchanged. [All modes; Runtime|Test; pure/read; setter mutates]
	Lit: boolean
	-- A lit sprite's tangent-space normal map, laid like its image; point lights then light it by the angle to the light. Null: flat. [All modes; Runtime|Test; pure/read; setter mutates]
	NormalMap: AssetRef?
	-- The draw order within the sorting layer: higher values draw over lower ones, equal values in canonical entity order. [All modes; Runtime|Test; pure/read; setter mutates]
	OrderInLayer: number
	-- How many texels of the image make one unit of the entity's local space; the sprite's size is its texels divided by this. [All modes; Runtime|Test; pure/read; setter mutates]
	PixelsPerUnit: number
	-- Set Frame to the index of the sprite sheet's frame named name; an error names the sheet when it has no such frame. [All modes; Runtime|Test; mutates]
	SetFrameByName: (self: SpriteRenderer, name: string) -> ()
	-- The sprite sheet whose frame Frame is drawn; null draws Texture whole. [All modes; Runtime|Test; pure/read; setter mutates]
	Sheet: AssetRef?
	-- The sorting layer name from project settings; later layers draw over earlier ones, and an undeclared name draws in the first. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	SortingLayer: string
	-- The texture drawn whole, pivoted at its centre, when Sheet is null; null draws the built-in white square. [All modes; Runtime|Test; pure/read; setter mutates]
	Texture: AssetRef?
end

-- Marks scenery that rarely moves, so the renderer keeps its meshes in the static set instead of extracting them every frame; moving a static entity is correct but rebuilds its cell and renders it without interpolation.
declare extern type Static with
	-- What the component covers: the entity and its descendants, the entity alone, or nothing below it (an opt-out inside a static subtree). [All modes; Runtime|Test; pure/read; setter mutates]
	Scope: StaticScope
end

-- An anchor whose island, another scene, a play session places under it at a tick the simulation fixes, by script, by distance or at the start, and destroys again at an unload; the island's entities get ids derived from the anchor's.
declare extern type SubScene with
	-- World ticks from a load request to the island's placement: the window its preparation has. [All modes; Runtime|Test; pure/read; setter mutates]
	ActivationDelayTicks: number
	-- The world tick the pending or last load placed, or places, the island at; written by the engine only. [All modes; Runtime|Test; pure/read]
	ActivationTick: number
	-- The point Distance measures to, in the anchor's space. [All modes; Runtime|Test; pure/read; setter mutates]
	Center: vector
	-- Request this anchor's island: an Unloaded or Failed anchor goes Preparing with ActivationTick the world's tick now plus ActivationDelayTicks, and the SubScenes phase of that tick places it (OnSubSceneLoaded then follows); a load while Unloading keeps the island. Preparing and Loaded anchors are unchanged. Works in a play session. [All modes; Runtime|Test; mutates]
	Load: (self: SubScene) -> ()
	-- Distance loads the island when Source comes within this distance of Center. [All modes; Runtime|Test; pure/read; setter mutates]
	LoadDistance: number
	-- A Manual anchor's island is placed at the session's start, with the world. [All modes; Runtime|Test; pure/read; setter mutates]
	LoadOnStart: boolean
	-- What loads the island: scripts (Manual) or the Source entity's distance (Distance). [All modes; Runtime|Test; pure/read; setter mutates]
	Mode: SubSceneMode
	-- The island's far silhouette, which the engine disables while the island is loaded; null for none. [All modes; Runtime|Test; pure/read; setter mutates]
	Proxy: Entity?
	-- The island: a scene authored in world space, placed under this anchor (keep the anchor's transform the identity). [All modes; Runtime|Test; pure/read; setter mutates]
	Scene: AssetRef?
	-- Distance's moving entity (the boat, the player), whose world position is measured. [All modes; Runtime|Test; pure/read; setter mutates]
	Source: Entity?
	-- Where the island is; written by the engine only. [All modes; Runtime|Test; pure/read]
	State: SubSceneState
	-- Release this anchor's island: a Loaded anchor goes Unloading and the next SubScenes phase destroys the island (OnSubSceneUnloaded then follows); a Preparing one is cancelled to Unloaded. Unloaded, Unloading and Failed anchors are unchanged. Works in a play session. [All modes; Runtime|Test; mutates]
	Unload: (self: SubScene) -> ()
	-- Distance unloads the island when Source goes beyond this distance of Center; at least LoadDistance. [All modes; Runtime|Test; pure/read; setter mutates]
	UnloadDistance: number
end

-- A ball and socket whose swing and twist are limited and can be motorized, like a shoulder or a bucket's bail. The entity's X axis is the twist axis; PlaneHalfConeAngle limits its swing about the entity's Y axis and NormalHalfConeAngle about its Z axis (Jolt's plane axis is the entity's Z).
declare extern type SwingTwistJoint with
	-- The joint's point in this entity's space, in metres (its scale applies); the entity's X axis is its twist axis, and PlaneHalfConeAngle limits its swing about the entity's Y axis and NormalHalfConeAngle about its Z axis. [All modes; Runtime|Test; pure/read; setter mutates]
	Anchor: vector
	-- The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakForce: number
	-- The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks. [All modes; Runtime|Test; pure/read; setter mutates]
	BreakTorque: number
	-- Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made. [All modes; Runtime|Test; pure/read; setter mutates]
	Broken: boolean
	-- Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into. [All modes; Runtime|Test; pure/read; setter mutates]
	CollideConnected: boolean
	-- The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world. [All modes; Runtime|Test; pure/read; setter mutates]
	ConnectedBody: Entity?
	-- The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce. [All modes; Runtime|Test; pure/read]
	GetForce: (self: SwingTwistJoint) -> number
	-- The joint's swing in degrees from the pose it was made in, after the last physics step: about the entity's Y axis (limited by PlaneHalfConeAngle) and about its Z axis (limited by NormalHalfConeAngle). [All modes; Runtime|Test; pure/read]
	GetSwingAngles: (self: SwingTwistJoint) -> (number, number)
	-- The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque. [All modes; Runtime|Test; pure/read]
	GetTorque: (self: SwingTwistJoint) -> number
	-- The joint's twist about its twist axis (the entity's X axis) in degrees from the pose it was made in, after the last physics step. [All modes; Runtime|Test; pure/read]
	GetTwistAngle: (self: SwingTwistJoint) -> number
	-- The friction torque, in newton metres, that resists turning while the motors are Off. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxFrictionTorque: number
	-- The damping ratio of the Position motor's spring: 0 oscillates, 1 is critically damped. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorDamping: number
	-- The frequency of the spring a Position motor drives with, in hertz: higher is stiffer (2 Hz is Jolt's default). [All modes; Runtime|Test; pure/read; setter mutates]
	MotorFrequency: number
	-- The most torque each motor applies, in newton metres. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorMaxTorque: number
	-- The angular velocity Velocity motors drive to, in degrees per second about the joint's X, Y and Z axes. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorTargetAngularVelocity: vector
	-- The rotation Position motors drive to, relative to the authored pose, in the joint's frame (X the twist axis); normalized when used. [All modes; Runtime|Test; pure/read; setter mutates]
	MotorTargetRotation: Quat
	-- The most the twist axis swings about the entity's Z axis, in degrees. [All modes; Runtime|Test; pure/read; setter mutates]
	NormalHalfConeAngle: number
	-- The most the twist axis swings about the entity's Y axis, in degrees. [All modes; Runtime|Test; pure/read; setter mutates]
	PlaneHalfConeAngle: number
	-- The joint's solver position steps: 0 is the world's 2; more corrects its drift harder. [All modes; Runtime|Test; pure/read; setter mutates]
	PositionSteps: number
	-- What the swing motor does: Off, drive to a target angular velocity, or to MotorTargetRotation. [All modes; Runtime|Test; pure/read; setter mutates]
	SwingMotor: JointMotorMode
	-- How the swing is limited: an elliptic Cone or a Pyramid of the two half angles. [All modes; Runtime|Test; pure/read; setter mutates]
	SwingType: JointSwingType
	-- The largest twist about the twist axis, in degrees from the authored pose. [All modes; Runtime|Test; pure/read; setter mutates]
	TwistMaxAngle: number
	-- The smallest twist about the twist axis, in degrees from the authored pose; above TwistMaxAngle the joint is invalid. [All modes; Runtime|Test; pure/read; setter mutates]
	TwistMinAngle: number
	-- What the twist motor does: Off, drive to a target angular velocity, or to MotorTargetRotation. [All modes; Runtime|Test; pure/read; setter mutates]
	TwistMotor: JointMotorMode
	-- The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints'). [All modes; Runtime|Test; pure/read; setter mutates]
	VelocitySteps: number
end

-- An opaque coroutine handle owned by one script VM.
declare extern type TaskHandle with
end

-- A heightfield laid out under the entity and drawn with up to eight material layers blended by two splat maps; sculpt, paint and cut holes in it with terrain.edit.
declare extern type Terrain with
	-- Whether the terrain casts shadows from its lights, within each light's ShadowDistance (a terrain made before version 2 casts none until set). [All modes; Runtime|Test; pure/read; setter mutates]
	CastShadows: boolean
	-- The height of the largest heightfield sample above the entity's origin, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	HeightScale: number
	-- The heightfield whose samples shape the terrain, its holes cut from what is drawn and what collides; null draws nothing. [All modes; Runtime|Test; pure/read; setter mutates]
	Heightfield: AssetRef?
	-- At most eight material layers: the first four weighed by SplatMap's red, green, blue and alpha channels, the next four by SplatMap2's; empty draws one white layer. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Layers: {{BaseColorMap: AssetRef?, NormalMap: AssetRef?, Tint: Color, Tiling: number, Roughness: number, Metallic: number, Triplanar: boolean, Surface: string, Friction: number, Restitution: number}}
	-- Scales the distances at which the terrain's chunks drop detail; above 1 keeps detail farther. [All modes; Runtime|Test; pure/read; setter mutates]
	LodBias: number
	-- Whether shadows fall on the terrain. [All modes; Runtime|Test; pure/read; setter mutates]
	ReceiveShadows: boolean
	-- Read the world-space height of the terrain's surface under the world point position (its XZ in the terrain's local space, the surface there, back to world space); nil outside the terrain, over a hole or without a loaded heightfield. [All modes; Runtime|Test; pure/read]
	SampleHeight: (self: Terrain, position: vector) -> number?
	-- Read the layer (1-based) of the terrain cell under the world point position: the layer whose splat weight is largest at the cell's centre, ties to the lower, the one a TerrainCollider's contacts use there when it names a Surface; nil where SampleHeight is nil or when a splat map is not a raw data texture. [All modes; Runtime|Test; pure/read]
	SampleLayer: (self: Terrain, position: vector) -> number?
	-- Read the world-space unit normal of the terrain's surface under the world point position; nil where SampleHeight is nil. [All modes; Runtime|Test; pure/read]
	SampleNormal: (self: Terrain, position: vector) -> vector?
	-- How many levels of detail coarser than its view's level each chunk casts its shadow with, clamped to the coarsest level: fewer triangles for the shadow maps. [All modes; Runtime|Test; pure/read; setter mutates]
	ShadowLodOffset: number
	-- The terrain's extent along its local X and Z axes from the entity's origin, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	Size: vector
	-- The texture whose channels weigh the first four layers per point (a data texture, imported with Usage Linear and Compression None); null draws the first layer alone. [All modes; Runtime|Test; pure/read; setter mutates]
	SplatMap: AssetRef?
	-- The texture whose channels weigh the fifth to eighth layers per point, a data texture of SplatMap's size (terrain.edit makes it at the first paint of one of them); null weighs them nothing. [All modes; Runtime|Test; pure/read; setter mutates]
	SplatMap2: AssetRef?
	-- The slope from level, in degrees, past which a Triplanar layer blends from its top projection to its side projections, which it takes alone 10 degrees steeper. [All modes; Runtime|Test; pure/read; setter mutates]
	TriplanarSlope: number
end

-- The entity's Terrain as a static height field in the physics world, colliding with exactly the surface that is drawn.
declare extern type TerrainCollider with
	-- The friction coefficient of the terrain's own static body (unused when the terrain joins another body, as Layer, and replaced by a ColliderSurface on the entity); a contact uses the geometric mean of its two sides' values. [All modes; Runtime|Test; pure/read; setter mutates]
	Friction: number
	-- Physics layer name from project settings, of the terrain's own static body (unused when the terrain joins another body: a RigidBody on or above the entity, or a collider-only ancestor's). A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Layer: string
	-- The bounciness of the terrain's own static body, from 0 to 1 (unused when the terrain joins another body, as Layer, and replaced by a ColliderSurface on the entity); a contact uses the larger of its two sides' values. [All modes; Runtime|Test; pure/read; setter mutates]
	Restitution: number
end

-- Draws a text string on the screen or in the world.
declare extern type Text with
	-- How the lines are aligned to each other. [All modes; Runtime|Test; pure/read; setter mutates]
	Alignment: TextAlignment
	-- Screen space: the point of the viewport the text is placed at, normalized: (0, 0) is the top-left corner and (1, 1) the bottom-right, X to the right and Y down; (0.5, 0.5) is the centre. [All modes; Runtime|Test; pure/read; setter mutates]
	Anchor: vector
	-- Whether world-space text always faces the camera. [All modes; Runtime|Test; pure/read; setter mutates]
	Billboard: boolean
	-- The linear text colour with opacity in the fourth component. [All modes; Runtime|Test; pure/read; setter mutates]
	Color: Color
	-- The font; null uses the default font. [All modes; Runtime|Test; pure/read; setter mutates]
	Font: AssetRef?
	-- Screen space: a further offset from the anchor in pixels at the 1080p reference resolution (scaled with the viewport's height), X to the right and Y down. [All modes; Runtime|Test; pure/read; setter mutates]
	Offset: vector
	-- The point of the text block that sits on the anchor (Screen space) or at the entity's origin (World space), normalized to the block: (0, 0) is its top-left corner and (1, 1) its bottom-right. [All modes; Runtime|Test; pure/read; setter mutates]
	Pivot: vector
	-- The em size. Screen space: pixels at the 1080p reference resolution, scaled by the viewport's height / 1080. World space: an em of Size / 100 metres (100 world-text pixels per metre) before the entity's scale, in the entity's local XY plane or facing the camera with Billboard, so the default 32 is 0.32 m. [All modes; Runtime|Test; pure/read; setter mutates]
	Size: number
	-- Whether the text is placed on the screen or in the world. [All modes; Runtime|Test; pure/read; setter mutates]
	Space: TextSpace
	-- The UTF-8 text; a line feed starts a new line. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Text: string
end

-- The solid cells of a tilemap as 2D colliders: each chunk's solid cells merged into boxes, one static compound without a RigidBody2D.
declare extern type TilemapCollider with
	-- Whether the collider only detects overlaps instead of colliding. [All modes; Runtime|Test; pure/read; setter mutates]
	IsTrigger: boolean
	-- The tilemap whose solid cells collide; null takes the entity's TilemapRenderer.Tilemap. [All modes; Runtime|Test; pure/read; setter mutates]
	Tilemap: AssetRef?
end

-- Draws a tilemap's tiles in the entity's XY plane, each tile as a sprite of its palette entry's sheet frame.
declare extern type TilemapRenderer with
	-- The linear colour every tile's texels are multiplied with, with opacity in the fourth component. [All modes; Runtime|Test; pure/read; setter mutates]
	Color: Color
	-- Whether 2D lights light the tiles; unlit tiles keep their texels unchanged. [All modes; Runtime|Test; pure/read; setter mutates]
	Lit: boolean
	-- The draw order within the sorting layer, among the sprites: higher values draw over lower ones, equal values in canonical entity order. [All modes; Runtime|Test; pure/read; setter mutates]
	OrderInLayer: number
	-- How many texels of a tile's frame make one unit of the entity's local space, as a sprite's. [All modes; Runtime|Test; pure/read; setter mutates]
	PixelsPerUnit: number
	-- The sorting layer name from project settings; the tilemap sorts with the sprites, and an undeclared name draws in the first. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	SortingLayer: string
	-- The tilemap whose tiles are drawn; null draws nothing. [All modes; Runtime|Test; pure/read; setter mutates]
	Tilemap: AssetRef?
end

-- Draws a ribbon behind the entity from the positions it recorded, unlit and fogged, after the particles: width and colour over its age or length, a texture along it, facing the camera or lying on a surface. Presentation only, like particles.
declare extern type Trail with
	-- Whether the ribbon faces the camera or lies flat across SurfaceNormal. [All modes; Runtime|Test; pure/read; setter mutates]
	Alignment: TrailAlignment
	-- How the ribbon is blended into the image. [All modes; Runtime|Test; pure/read; setter mutates]
	Blend: ParticleBlend
	-- Drop every recorded point of the trail; it records on from its entity's next position. [All modes; Runtime|Test; mutates]
	Clear: (self: Trail) -> ()
	-- The ribbon's linear colour with opacity in the fourth component. [All modes; Runtime|Test; pure/read; setter mutates]
	Color: Color
	-- At most eight colours multiplying Color along the trail, in ascending Time (by CurveAxis), interpolated linearly; empty keeps Color. [All modes; Runtime|Test; pure/read; setter mutates]
	ColorKeys: {{Time: number, Color: Color}}
	-- Whether the keys' Time is a point's age over Lifetime or its distance from the head over the trail's length. [All modes; Runtime|Test; pure/read; setter mutates]
	CurveAxis: TrailCurveAxis
	-- Whether the trail records new points; its recorded points age out either way. [All modes; Runtime|Test; pure/read; setter mutates]
	Emitting: boolean
	-- Read the trail's recorded points after the last Particles phase (0 before the first). Trails are presentation state the frame phase records, so the count depends on frame pacing: it raises an error in a fixed-step callback (OnFixedUpdate, a task, a physics, animation or UI event) and is read in OnUpdate, OnLateUpdate or a test case; never let it drive gameplay. [All modes; Runtime|Test; pure/read]
	GetPointCount: (self: Trail) -> number
	-- Multiplies the colour (not its opacity), so above 1 the ribbon is brighter than white and blooms. [All modes; Runtime|Test; pure/read; setter mutates]
	Intensity: number
	-- The distance in metres (Distance) or the time in seconds (Time) between points; 0 records one every tick. [All modes; Runtime|Test; pure/read; setter mutates]
	Interval: number
	-- How long a point lives on the world's clock, in seconds. [All modes; Runtime|Test; pure/read; setter mutates]
	Lifetime: number
	-- The most points held; past it the oldest drops. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxPoints: number
	-- Whether a new point is recorded by the distance moved or by the time passed since the last. [All modes; Runtime|Test; pure/read; setter mutates]
	Spacing: TrailSpacing
	-- The world-space normal of the plane a Surface ribbon lies in (up for a wake); not zero. [All modes; Runtime|Test; pure/read; setter mutates]
	SurfaceNormal: vector
	-- The ribbon's texture, its U across and V along the trail; null draws it white. [All modes; Runtime|Test; pure/read; setter mutates]
	Texture: AssetRef?
	-- Whether the texture stretches once over the trail or repeats every TileLength metres. [All modes; Runtime|Test; pure/read; setter mutates]
	TextureMode: TrailTextureMode
	-- The length one repeat of the texture covers with Tile, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	TileLength: number
	-- The ribbon's width in metres, which WidthKeys scale along it. [All modes; Runtime|Test; pure/read; setter mutates]
	Width: number
	-- At most eight factors of Width along the trail, in ascending Time (by CurveAxis), interpolated linearly; empty keeps Width. [All modes; Runtime|Test; pure/read; setter mutates]
	WidthKeys: {{Time: number, Size: number}}
end

-- Positions, rotates and scales the entity relative to its parent.
declare extern type Transform with
	-- Rotation relative to the parent as Euler angles in degrees, applied Z, then X, then Y. [All modes; Runtime|Test; pure/read; setter mutates]
	EulerAngles: vector
	-- World direction of local -Z. [All modes; Runtime|Test; pure/read]
	Forward: (self: Transform) -> vector
	-- Transform a world point into local space. [All modes; Runtime|Test; pure/read]
	InverseTransformPoint: (self: Transform, point: vector) -> vector
	-- Face the target using world up +Y by default; reject coincident or parallel directions. [All modes; Runtime|Test; mutates]
	LookAt: (self: Transform, target: vector, up: vector?) -> ()
	-- The rendered world position, interpolated between fixed steps, in metres (read-only). [All modes; Runtime|Test; pure/read]
	RenderPosition: vector
	-- The rendered world rotation, interpolated between fixed steps (read-only). [All modes; Runtime|Test; pure/read]
	RenderRotation: Quat
	-- World direction of local +X. [All modes; Runtime|Test; pure/read]
	Right: (self: Transform) -> vector
	-- Rotate using deterministic Z-X-Y Euler degrees in Local space by default. [All modes; Runtime|Test; mutates]
	Rotate: (self: Transform, eulerDegrees: vector, space: Space?) -> ()
	-- Rotation relative to the parent: a unit quaternion written [x, y, z, w]. [All modes; Runtime|Test; pure/read; setter mutates]
	Rotation: Quat
	-- Scale along the local axes; each component's magnitude is at least 0.0001. [All modes; Runtime|Test; pure/read; setter mutates]
	Scale: vector
	-- Set optional world pose and reset interpolation. [All modes; Runtime|Test; mutates]
	Teleport: (self: Transform, position: vector?, rotation: Quat?) -> ()
	-- Rotate a direction into world space without translation or scale. [All modes; Runtime|Test; pure/read]
	TransformDirection: (self: Transform, direction: vector) -> vector
	-- Transform a point using world translation, rotation and scale. [All modes; Runtime|Test; pure/read]
	TransformPoint: (self: Transform, point: vector) -> vector
	-- Translate in Local orientation by default, or World axes. [All modes; Runtime|Test; mutates]
	Translate: (self: Transform, delta: vector, space: Space?) -> ()
	-- Position relative to the parent, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	Translation: vector
	-- World direction of local +Y. [All modes; Runtime|Test; pure/read]
	Up: (self: Transform) -> vector
	-- Position in world space, in metres; writing it moves the entity through its parent. [All modes; Runtime|Test; pure/read; setter mutates]
	WorldPosition: vector
	-- Rotation in world space; writing it rotates the entity through its parent. [All modes; Runtime|Test; pure/read; setter mutates]
	WorldRotation: Quat
	-- Approximate scale in world space (read-only: a sheared parent chain has no exact one). [All modes; Runtime|Test; pure/read]
	WorldScale: vector
end

-- A UI button: a pointer click or Submit while focused raises OnUiClick.
declare extern type UiButton with
	-- Whether the widget takes keyboard and gamepad focus, from navigation, Ui.SetFocus or a pointer press; false: a press still activates it. [All modes; Runtime|Test; pure/read; setter mutates]
	Focusable: boolean
	-- Whether the widget takes the pointer, focus and input; false shows its Disabled tint and raises no event. [All modes; Runtime|Test; pure/read; setter mutates]
	Interactable: boolean
end

-- The root of a UI tree, laid out over the whole scene image in scene pixels and drawn after the game's text, or, in World mode, laid out in its own canvas pixels and drawn as a rectangle in the world.
declare extern type UiCanvas with
	-- The UI widget keyboard and gamepad navigation focuses first while nothing has focus; null: navigation starts only from a pointer press or Ui.SetFocus. [All modes; Runtime|Test; pure/read; setter mutates]
	DefaultFocus: Entity?
	-- The font of the canvas's texts whose own Font is null; null uses the default font. [All modes; Runtime|Test; pure/read; setter mutates]
	Font: AssetRef?
	-- Rounds every element's corners to whole scene pixels, so images and clips land on pixel corners. [All modes; Runtime|Test; pure/read; setter mutates]
	PixelSnap: boolean
	-- A World canvas's canvas pixels per world unit: its rectangle is WorldWidth x WorldHeight over this, centred on the entity. [All modes; Runtime|Test; pure/read; setter mutates]
	PixelsPerUnit: number
	-- MatchHeight: the canvas's height in canvas units, so one unit is the scene's height / ReferenceHeight scene pixels. [All modes; Runtime|Test; pure/read; setter mutates]
	ReferenceHeight: number
	-- Screen draws the canvas over the scene image; World draws it as a rectangle in the world at the entity's transform, depth-tested against the scene. [All modes; Runtime|Test; pure/read; setter mutates]
	RenderMode: UiCanvasRenderMode
	-- ConstantPixelSize: the scene pixels per canvas unit. [All modes; Runtime|Test; pure/read; setter mutates]
	ScaleFactor: number
	-- How canvas units map to scene pixels. [All modes; Runtime|Test; pure/read; setter mutates]
	ScaleMode: UiScaleMode
	-- Canvases draw in ascending SortOrder, ties in entity order; a later canvas draws over earlier ones. [All modes; Runtime|Test; pure/read; setter mutates]
	SortOrder: number
	-- The state tints of the canvas's widgets (buttons, toggles, sliders, scroll views and text inputs). [All modes; Runtime|Test; pure/read; setter mutates]
	Theme: {Normal: Color, Hovered: Color, Pressed: Color, Focused: Color, Disabled: Color}
	-- A World canvas's height in canvas pixels (its layout's scene resolution); Screen canvases ignore it. [All modes; Runtime|Test; pure/read; setter mutates]
	WorldHeight: number
	-- A World canvas's width in canvas pixels (its layout's scene resolution); Screen canvases ignore it. [All modes; Runtime|Test; pure/read; setter mutates]
	WorldWidth: number
end

-- Draws a sprite sheet frame, or a plain colour, over a UI element's rectangle.
declare extern type UiImage with
	-- Sliced: the canvas units each border texel takes. [All modes; Runtime|Test; pure/read; setter mutates]
	BorderScale: number
	-- The linear tint multiplied with the frame's texels, with opacity in the fourth component. [All modes; Runtime|Test; pure/read; setter mutates]
	Color: Color
	-- How the frame's texture is sampled. [All modes; Runtime|Test; pure/read; setter mutates]
	Filter: UiImageFilter
	-- The index of the frame in the sheet's Frames; a frame the sheet lacks draws nothing. [All modes; Runtime|Test; pure/read; setter mutates]
	Frame: number
	-- Whether the image catches the pointer for its nearest widget; false lets the pointer pass through it. [All modes; Runtime|Test; pure/read; setter mutates]
	RaycastTarget: boolean
	-- The sprite sheet whose frame is drawn; null draws a plain rectangle of Color. [All modes; Runtime|Test; pure/read; setter mutates]
	Sheet: AssetRef?
	-- Whether the frame stretches or keeps its 9-slice borders. [All modes; Runtime|Test; pure/read; setter mutates]
	Type: UiImageType
end

-- A container that places its children's rectangles in a stack, a grid or a flexible row or column.
declare extern type UiLayout with
	-- Grid: the size of each cell in canvas units. [All modes; Runtime|Test; pure/read; setter mutates]
	CellSize: vector
	-- Grid: the cells per row (Horizontal, HorizontalReverse) or per column (Vertical); 0 fits as many as the container holds. [All modes; Runtime|Test; pure/read; setter mutates]
	Columns: number
	-- Where each child sits across the main axis. [All modes; Runtime|Test; pure/read; setter mutates]
	CrossAlignment: UiCrossAlignment
	-- The main axis the children follow. [All modes; Runtime|Test; pure/read; setter mutates]
	Direction: UiLayoutDirection
	-- How the children are placed. [All modes; Runtime|Test; pure/read; setter mutates]
	Kind: UiLayoutKind
	-- Where the children sit along the main axis when they do not fill it. [All modes; Runtime|Test; pure/read; setter mutates]
	MainAlignment: UiMainAlignment
	-- Insets of the container's rectangle that the children are placed in. [All modes; Runtime|Test; pure/read; setter mutates]
	Padding: {Left: number, Top: number, Right: number, Bottom: number}
	-- The gaps between children, lines and cells along x and y, in canvas units. [All modes; Runtime|Test; pure/read; setter mutates]
	Spacing: vector
	-- Flex: whether a child that does not fit the line starts a new line. [All modes; Runtime|Test; pure/read; setter mutates]
	Wrap: boolean
end

-- How a UI element takes part in its parent's layout container: flex weights, a minimum size, or none.
declare extern type UiLayoutElement with
	-- Flex: the element's share of the main axis's free space. [All modes; Runtime|Test; pure/read; setter mutates]
	Grow: number
	-- Whether the element keeps its own placement and takes no space in the container. [All modes; Runtime|Test; pure/read; setter mutates]
	IgnoreLayout: boolean
	-- The size the element never goes below in a Stack or Flex container, in canvas units. [All modes; Runtime|Test; pure/read; setter mutates]
	MinSize: vector
	-- Flex: the element's share, times its preferred size, of the main axis's overflow. [All modes; Runtime|Test; pure/read; setter mutates]
	Shrink: number
end

-- Clips a UI element's descendants, not the element itself, to a shape.
declare extern type UiMask with
	-- The shape the descendants are clipped to; a descendant takes its nearest mask's shape, and the masks above that one bound it by their rectangles. [All modes; Runtime|Test; pure/read; setter mutates]
	Shape: UiMaskShape
	-- Whether the element's own UiImage or UiRawImage draws; false still masks by it and still catches the pointer by its RaycastTarget. [All modes; Runtime|Test; pure/read; setter mutates]
	ShowGraphic: boolean
end

-- Draws a texture, a camera's texture view or a plain colour over a UI element's rectangle, through a UV rectangle.
declare extern type UiRawImage with
	-- A camera with a CameraTarget whose texture view is drawn; without an image this render (no target, past a view's four) the element draws Color. [All modes; Runtime|Test; pure/read; setter mutates]
	Camera: Entity?
	-- The linear tint multiplied with the texels, with opacity in the fourth component; the colour drawn without a source. [All modes; Runtime|Test; pure/read; setter mutates]
	Color: Color
	-- How the texture is sampled. [All modes; Runtime|Test; pure/read; setter mutates]
	Filter: UiImageFilter
	-- Returns the photo SetPresentationImage shows, or nil. Frame-paced: a fixed-step gameplay callback raises an error. [All modes; Runtime|Test; pure/read]
	GetPresentationImage: (self: UiRawImage) -> string?
	-- Whether the image catches the pointer for its nearest widget; false lets the pointer pass through it. [All modes; Runtime|Test; pure/read; setter mutates]
	RaycastTarget: boolean
	-- Shows the photo named photo (Photos.Take's name; loaded from the photo folder when this session did not take it) in place of the element's Texture or Camera until it is cleared with nil, the element or its UiRawImage is removed, or the scene is replaced; never serialized, hashed or recorded. Until the photo is loaded, and when it is missing or unreadable, the element draws its Texture, its camera's view or its Color as authored. A fixed-step gameplay callback (OnFixedUpdate, a task, a physics, animation or UI event) raises an error: set it in OnUpdate or OnLateUpdate. [All modes; Runtime|Test; mutates]
	SetPresentationImage: (self: UiRawImage, photo: string?) -> ()
	-- The texture drawn; one that does not load draws nothing. Camera wins over it. [All modes; Runtime|Test; pure/read; setter mutates]
	Texture: AssetRef?
	-- The texture rectangle drawn, in normalized texture coordinates: x and y its corner (-16 to 16), z and w its width and height (1/4096 to 16), clamped to the edge outside 0 to 1. Scripts read and write it as a Color, whose r, g, b and a are x, y, width and height. [All modes; Runtime|Test; pure/read; setter mutates]
	UvRect: Color
end

-- A UI element's rectangle in its parent's (or its canvas's), in canvas units, x right and y down.
declare extern type UiRect with
	-- The anchor rectangle's bottom-right corner, normalized in the parent's rectangle; equal to AnchorMin for a fixed-size element. [All modes; Runtime|Test; pure/read; setter mutates]
	AnchorMax: vector
	-- The anchor rectangle's top-left corner, normalized in the parent's rectangle: (0, 0) its top-left corner, (1, 1) its bottom-right. [All modes; Runtime|Test; pure/read; setter mutates]
	AnchorMin: vector
	-- Whether the element's descendants are clipped to its rectangle. [All modes; Runtime|Test; pure/read; setter mutates]
	ClipChildren: boolean
	-- The point of the element that Position places, normalized to the element: (0, 0) its top-left corner, (1, 1) its bottom-right. [All modes; Runtime|Test; pure/read; setter mutates]
	Pivot: vector
	-- The pivot's offset from its point in the anchor rectangle, in canvas units, x right and y down. [All modes; Runtime|Test; pure/read; setter mutates]
	Position: vector
	-- The element's size in canvas units, added to the anchor rectangle's size (negative values inset stretched anchors); a container's child takes it as its preferred size. [All modes; Runtime|Test; pure/read; setter mutates]
	Size: vector
end

-- Turns a UI element, with its descendants, clockwise on screen about its pivot point.
declare extern type UiRotation with
	-- The turn in degrees, clockwise on screen about the UiRect's pivot point; a child turns with its parent and by its own Angle about its own pivot. Hit tests, navigation and drags follow the turned rectangle. [All modes; Runtime|Test; pure/read; setter mutates]
	Angle: number
end

-- A UI scroll view: clips its descendants and moves its Content by the scroll position, which the wheel, a drag and focus change.
declare extern type UiScrollView with
	-- The UI element below the scroll view that scrolls; null scrolls nothing. [All modes; Runtime|Test; pure/read; setter mutates]
	Content: Entity?
	-- Whether the widget takes keyboard and gamepad focus, from navigation, Ui.SetFocus or a pointer press; false: a press still activates it. [All modes; Runtime|Test; pure/read; setter mutates]
	Focusable: boolean
	-- Whether the content scrolls along x. [All modes; Runtime|Test; pure/read; setter mutates]
	Horizontal: boolean
	-- Whether the widget takes the pointer, focus and input; false shows its Disabled tint and raises no event. [All modes; Runtime|Test; pure/read; setter mutates]
	Interactable: boolean
	-- Canvas units the content is moved left (x) and up (y), read clamped to the content's overflow. [All modes; Runtime|Test; pure/read; setter mutates]
	ScrollPosition: vector
	-- Canvas units per wheel step and per navigation press. [All modes; Runtime|Test; pure/read; setter mutates]
	ScrollStep: number
	-- Whether the content scrolls along y. [All modes; Runtime|Test; pure/read; setter mutates]
	Vertical: boolean
end

-- A UI slider: the pointer drags its value between Min and Max and the directions along it step it, raising OnUiValueChanged.
declare extern type UiSlider with
	-- Horizontal puts Min at the left edge; Vertical puts it at the bottom edge; HorizontalReverse at the right edge. [All modes; Runtime|Test; pure/read; setter mutates]
	Direction: UiLayoutDirection
	-- A UI element below the slider stretched from the Min edge to the value; null for none. [All modes; Runtime|Test; pure/read; setter mutates]
	Fill: Entity?
	-- Whether the widget takes keyboard and gamepad focus, from navigation, Ui.SetFocus or a pointer press; false: a press still activates it. [All modes; Runtime|Test; pure/read; setter mutates]
	Focusable: boolean
	-- A UI element below the slider placed at the value; null for none. [All modes; Runtime|Test; pure/read; setter mutates]
	Handle: Entity?
	-- Whether the widget takes the pointer, focus and input; false shows its Disabled tint and raises no event. [All modes; Runtime|Test; pure/read; setter mutates]
	Interactable: boolean
	-- The value at the end edge (right; top when Vertical, left when HorizontalReverse). [All modes; Runtime|Test; pure/read; setter mutates]
	Max: number
	-- The value at the start edge (left; bottom when Vertical, right when HorizontalReverse); below Max. [All modes; Runtime|Test; pure/read; setter mutates]
	Min: number
	-- The change per navigation press along the slider; 0 is a tenth of the range. With WholeNumbers it is rounded to a whole number of at least 1. [All modes; Runtime|Test; pure/read; setter mutates]
	Step: number
	-- The value, read clamped to Min and Max (and rounded with WholeNumbers). [All modes; Runtime|Test; pure/read; setter mutates]
	Value: number
	-- Whether the value is rounded to whole numbers. [All modes; Runtime|Test; pure/read; setter mutates]
	WholeNumbers: boolean
end

-- Draws text in a UI element's rectangle, wrapped and aligned in it.
declare extern type UiText with
	-- How each line is aligned within the rectangle's width. [All modes; Runtime|Test; pure/read; setter mutates]
	Alignment: TextAlignment
	-- The linear text colour with opacity in the fourth component. [All modes; Runtime|Test; pure/read; setter mutates]
	Color: Color
	-- The font; null uses its canvas's Font, or the default font when the canvas names none. [All modes; Runtime|Test; pure/read; setter mutates]
	Font: AssetRef?
	-- Returns the presentation text SetPresentationText set, or nil. Frame-paced: a fixed-step gameplay callback raises an error. [All modes; Runtime|Test; pure/read]
	GetPresentationText: (self: UiText) -> string?
	-- Multiplies the font's line height. [All modes; Runtime|Test; pure/read; setter mutates]
	LineSpacing: number
	-- Whether the text catches the pointer for its nearest widget; false lets the pointer pass through it. [All modes; Runtime|Test; pure/read; setter mutates]
	RaycastTarget: boolean
	-- Shows text (at most 4096 bytes of UTF-8) in place of the element's Text until it is cleared with nil, the element or its UiText is removed, or the scene is replaced: frame-paced text such as a frame time or a performance readout, never serialized, hashed or recorded, so it never splits a replay. Layout and hit testing keep the authored Text's element. A fixed-step gameplay callback (OnFixedUpdate, a task, a physics, animation or UI event) raises an error: set it in OnUpdate or OnLateUpdate. [All modes; Runtime|Test; mutates]
	SetPresentationText: (self: UiText, text: string?) -> ()
	-- The em size in canvas units. [All modes; Runtime|Test; pure/read; setter mutates]
	Size: number
	-- The UTF-8 text; a line feed starts a new line. Scripts read localized strings with Loc.Get. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Text: string
	-- Where the text block sits in the rectangle's height. [All modes; Runtime|Test; pure/read; setter mutates]
	VerticalAlignment: UiTextVerticalAlignment
	-- Whether lines break at UAX #14's line-break opportunities, such as between words and between ideographs, to fit the rectangle's width. [All modes; Runtime|Test; pure/read; setter mutates]
	Wrap: boolean
end

-- A UI text field: while focused, typed characters insert at its caret and the editing keys edit it, raising OnUiTextChanged; Enter raises OnUiSubmit.
declare extern type UiTextInput with
	-- The caret, in codepoints from the start of Text, read clamped to Text's length; typing and the editing keys move it. [All modes; Runtime|Test; pure/read; setter mutates]
	Caret: number
	-- Whether the widget takes keyboard and gamepad focus, from navigation, Ui.SetFocus or a pointer press; false: a press still activates it. [All modes; Runtime|Test; pure/read; setter mutates]
	Focusable: boolean
	-- Whether the widget takes the pointer, focus and input; false shows its Disabled tint and raises no event. [All modes; Runtime|Test; pure/read; setter mutates]
	Interactable: boolean
	-- The most codepoints typing reaches; characters typed past it are dropped. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxLength: number
	-- A UI element below the input shown only while its Text is empty (a hint); null for none. [All modes; Runtime|Test; pure/read; setter mutates]
	Placeholder: Entity?
	-- The field's UTF-8 text: typing inserts at the caret; a script's write raises no OnUiTextChanged. A value a script writes holds at most 4096 bytes of text. [All modes; Runtime|Test; pure/read; setter mutates]
	Text: string
	-- A UI element below the input whose UiText shows the input's Text, with the caret while focused; null shows nothing. [All modes; Runtime|Test; pure/read; setter mutates]
	TextElement: Entity?
end

-- A UI toggle: a pointer click or Submit while focused flips IsOn and raises OnUiValueChanged; Graphic shows while it is on.
declare extern type UiToggle with
	-- Whether the widget takes keyboard and gamepad focus, from navigation, Ui.SetFocus or a pointer press; false: a press still activates it. [All modes; Runtime|Test; pure/read; setter mutates]
	Focusable: boolean
	-- A UI element below the toggle (its check mark) that is drawn and hit only while the toggle is on; null for none. [All modes; Runtime|Test; pure/read; setter mutates]
	Graphic: Entity?
	-- Whether the widget takes the pointer, focus and input; false shows its Disabled tint and raises no event. [All modes; Runtime|Test; pure/read; setter mutates]
	Interactable: boolean
	-- Whether the toggle is on. [All modes; Runtime|Test; pure/read; setter mutates]
	IsOn: boolean
end

-- Makes the entity a wheel of the nearest WheeledVehicle above it: in play the engine writes its pose at each step, so its mesh rides the suspension, steers and spins.
declare extern type VehicleWheel with
	-- How quickly the wheel's spin slows down by itself, per second. [All modes; Runtime|Test; pure/read; setter mutates]
	AngularDamping: number
	-- The wheel's spin speed about its axle in degrees per second after the last physics step, positive rolling forward. [All modes; Runtime|Test; pure/read]
	GetAngularVelocity: (self: VehicleWheel) -> number
	-- Where the wheel touched the ground in the last physics step: the world point, the ground's normal and the collider entity (nil when that collider or its body's owner is disabled or destroyed); three nils while the wheel is in the air. Physics.GetSurface reads that collider's friction. [All modes; Runtime|Test; pure/read]
	GetContact: (self: VehicleWheel) -> (vector?, vector?, Entity?)
	-- The surface the wheel touched in the last physics step, as Physics.GetSurface reads its collider, and on a terrain whose layers name surfaces the layer of the cell under the tyre (its Layer and Name, whose Friction the tyre's grip combined with); nil while the wheel is in the air or that collider is disabled or destroyed. [All modes; Runtime|Test; pure/read]
	GetContactSurface: (self: VehicleWheel) -> SurfaceInfo?
	-- The wheel's spin about its axle in degrees, in [0, 360), after the last physics step. [All modes; Runtime|Test; pure/read]
	GetRotation: (self: VehicleWheel) -> number
	-- The tyre's slip in the last physics step, 0 and 0 in the air: the longitudinal slip ratio (how far the tread's speed differs from the ground's, relative to it: 0 rolling freely, larger as the wheel spins or locks) and the lateral slip angle in degrees, in [0, 90], which LongitudinalFriction and LateralFriction turn into grip. [All modes; Runtime|Test; pure/read]
	GetSlip: (self: VehicleWheel) -> (number, number)
	-- The wheel's steer angle in degrees after the last physics step, positive to the right as Steering is (Steering times MaxSteerAngle). [All modes; Runtime|Test; pure/read]
	GetSteerAngle: (self: VehicleWheel) -> number
	-- The force the suspension pushed the body with in the last physics step, in newtons (0 in the air). [All modes; Runtime|Test; pure/read]
	GetSuspensionForce: (self: VehicleWheel) -> number
	-- The suspension's length in metres after the last physics step, from its attachment point to the wheel's centre: SuspensionMaxLength in the air, shorter as the spring compresses, never below SuspensionMinLength. [All modes; Runtime|Test; pure/read]
	GetSuspensionLength: (self: VehicleWheel) -> number
	-- The wheel's moment of inertia about its axle. [All modes; Runtime|Test; pure/read; setter mutates]
	Inertia: number
	-- Whether the wheel's cast found ground within its suspension in the last physics step. [All modes; Runtime|Test; pure/read]
	IsTouching: (self: VehicleWheel) -> boolean
	-- The tyre's grip sideways by its slip angle in degrees (X), which the ground's friction scales; at most eight keys. [All modes; Runtime|Test; pure/read; setter mutates]
	LateralFriction: {{X: number, Y: number}}
	-- The tyre's grip forward and back by its slip ratio (X), which the ground's friction scales; at most eight keys. [All modes; Runtime|Test; pure/read; setter mutates]
	LongitudinalFriction: {{X: number, Y: number}}
	-- The brake's torque at a full Brake, in newton metres. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxBrakeTorque: number
	-- The hand brake's torque at a full HandBrake, in newton metres; 0 for a wheel without one. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxHandBrakeTorque: number
	-- The wheel's steer at full lock, in degrees; 0 for a wheel that does not steer. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxSteerAngle: number
	-- The wheel's radius, in metres (never scaled). [All modes; Runtime|Test; pure/read; setter mutates]
	Radius: number
	-- The suspension's damping ratio: 0 bounces, 1 is critically damped. [All modes; Runtime|Test; pure/read; setter mutates]
	SpringDamping: number
	-- The suspension spring's natural frequency, in hertz, above 0: higher is stiffer. [All modes; Runtime|Test; pure/read; setter mutates]
	SpringFrequency: number
	-- The suspension's longest length, at full droop, in metres: the wheel hangs at its authored place at this length. [All modes; Runtime|Test; pure/read; setter mutates]
	SuspensionMaxLength: number
	-- The suspension's shortest length, fully compressed, in metres; at most SuspensionMaxLength. [All modes; Runtime|Test; pure/read; setter mutates]
	SuspensionMinLength: number
	-- How far the spring is compressed at full droop, in metres, so it pushes already there. [All modes; Runtime|Test; pure/read; setter mutates]
	SuspensionPreload: number
	-- The wheel's width, in metres (never scaled); a Cylinder cast uses it. [All modes; Runtime|Test; pure/read; setter mutates]
	Width: number
end

-- The light the scene's Fog scatters: the sun's shafts, a spot light's cone and a lamp's halo in the fog, in a froxel volume out to MaxDistance, beyond which the Fog goes on without them (one per scene, on the Fog's entity). Presentation only.
declare extern type VolumetricFog with
	-- How much the fog scatters light forward: 0 alike in every direction, toward 0.9 a bright halo looking into a light, negative backward. [All modes; Runtime|Test; pure/read; setter mutates]
	Anisotropy: number
	-- A multiplier of the point and spot lights' light in the fog: a brighter beam or halo without a thicker fog. [All modes; Runtime|Test; pure/read; setter mutates]
	LightIntensity: number
	-- The view depth, in metres, the volume reaches (the camera's far clip if nearer); beyond it the Fog is drawn without shafts. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxDistance: number
	-- The froxels' size and the depth slices: Low is cheapest, High finest in depth, Ultra finest across the view. Removing the component turns the volume off. [All modes; Runtime|Test; pure/read; setter mutates]
	Quality: VolumetricFogQuality
	-- The share of the Fog's extinction that scatters the lights toward the eye, from none (0) to all (1). [All modes; Runtime|Test; pure/read; setter mutates]
	Scattering: number
	-- A multiplier of the directional lights' light in the fog: brighter shafts without a thicker fog. [All modes; Runtime|Test; pure/read; setter mutates]
	SunIntensity: number
end

-- A body of water at the entity's world height: an unbounded Ocean or a bounded Rectangle, with Gerstner waves of the world's time that scripts, the physics and the renderer sample alike.
declare extern type Water with
	-- The metres of water column over which the bottom fades toward DeepColor. [All modes; Runtime|Test; pure/read; setter mutates]
	Clarity: number
	-- The water's horizontal flow along its local X and Z axes, in metres per second; it carries floating bodies and moves no wave. [All modes; Runtime|Test; pure/read; setter mutates]
	Current: vector
	-- The linear colour deep water absorbs toward. [All modes; Runtime|Test; pure/read; setter mutates]
	DeepColor: Color
	-- The fluid's density, which Buoyancy floats bodies against, in kilograms per cubic metre. [All modes; Runtime|Test; pure/read; setter mutates]
	Density: number
	-- How far a Rectangle's volume reaches below its base, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	Depth: number
	-- How fast the detail normals drift along the water's local X and Z axes, in metres per second. [All modes; Runtime|Test; pure/read; setter mutates]
	DetailDrift: vector
	-- How strongly the small-scale detail normals ripple the surface. [All modes; Runtime|Test; pure/read; setter mutates]
	DetailNormalStrength: number
	-- The metres one repeat of the detail normal map covers. [All modes; Runtime|Test; pure/read; setter mutates]
	DetailScale: number
	-- How much foam the crests and the shallows show: 0 none. [All modes; Runtime|Test; pure/read; setter mutates]
	FoamAmount: number
	-- The foam's texture; null takes the built-in WaterFoam. [All modes; Runtime|Test; pure/read; setter mutates]
	FoamTexture: AssetRef?
	-- How far a Rectangle's volume reaches above its base, in metres; reach a cave's ceiling so the Ocean is masked in the cave. [All modes; Runtime|Test; pure/read; setter mutates]
	Headroom: number
	-- Whether the world point position lies under this water's own surface at time (default Time.GetTime()), and within a Rectangle's volume; other waters' masks aside. A position beyond 1e9 m in any coordinate is an error. [All modes; Runtime|Test; pure/read]
	IsUnderwater: (self: Water, position: vector, time: number?) -> boolean
	-- The detail normal map; null takes the built-in WaterNormal. [All modes; Runtime|Test; pure/read; setter mutates]
	NormalMap: AssetRef?
	-- How far the waves bend the view of what lies under the surface. [All modes; Runtime|Test; pure/read; setter mutates]
	RefractionStrength: number
	-- The surface's perceptual roughness: low is a sharp sun glint and clear reflections. [All modes; Runtime|Test; pure/read; setter mutates]
	Roughness: number
	-- Read the world height of this water's own surface under the world point position at time seconds of world time (default Time.GetTime()), masking aside; nil outside a Rectangle's footprint. A position beyond 1e9 m in any coordinate is an error. [All modes; Runtime|Test; pure/read]
	SampleHeight: (self: Water, position: vector, time: number?) -> number?
	-- Read the world unit normal of this water's own surface under the world point position at time (default Time.GetTime()); nil where SampleHeight is nil. A position beyond 1e9 m in any coordinate is an error. [All modes; Runtime|Test; pure/read]
	SampleNormal: (self: Water, position: vector, time: number?) -> vector?
	-- Read the velocity of this water's surface under the world point position at time (default Time.GetTime()): the waves' motion there plus the water's Current, in metres per second; nil where SampleHeight is nil. A position beyond 1e9 m in any coordinate is an error. [All modes; Runtime|Test; pure/read]
	SampleVelocity: (self: Water, position: vector, time: number?) -> vector?
	-- The linear colour of shallow water, over the bottom it shows. [All modes; Runtime|Test; pure/read; setter mutates]
	ShallowColor: Color
	-- Ocean (unbounded, one a scene) or Rectangle (a box; it masks the Ocean inside its volume, so a cave lake below the sea is dry above its surface). [All modes; Runtime|Test; pure/read; setter mutates]
	Shape: WaterShape
	-- The water column, in metres, under which foam gathers where the surface meets the ground or an object. [All modes; Runtime|Test; pure/read; setter mutates]
	ShoreFoamDepth: number
	-- A Rectangle's extent along the entity's local X and Z axes, centred on it, in local units (its scale applies). [All modes; Runtime|Test; pure/read; setter mutates]
	Size: vector
	-- The unlit linear radiance the view under the surface fades to, and the surface's colour seen from below outside Snell's window: make it about as bright as the lit scene it veils (the default suits daylight; dim it at dusk, at night and in caves). [All modes; Runtime|Test; pure/read; setter mutates]
	UnderwaterColor: Color
	-- The distance, in metres, over which the fog under the surface veils about 63 % (1 - 1/e) of what lies behind. [All modes; Runtime|Test; pure/read; setter mutates]
	UnderwaterVisibility: number
	-- Multiplies every wave's amplitude: 0 is calm, above 1 a storm. [All modes; Runtime|Test; pure/read; setter mutates]
	WaveScale: number
	-- At most eight Gerstner waves summed over the base; empty is a calm surface. [All modes; Runtime|Test; pure/read; setter mutates]
	Waves: {{Direction: number, Wavelength: number, Amplitude: number, Steepness: number, Speed: number, Phase: number}}
end

-- The scene's rain or snow round the camera, which stops at what casts a shadow and at terrains, and its wetness, which darkens and glosses the surfaces open to the sky (one per scene). Presentation only.
declare extern type Weather with
	-- The half side of the box of drops round the camera, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	Area: number
	-- The linear colour of the drops and splashes, lit by the view's lights, with their opacity in the fourth component. [All modes; Runtime|Test; pure/read; setter mutates]
	Color: Color
	-- The length of a rain streak, in metres; snow ignores it. [All modes; Runtime|Test; pure/read; setter mutates]
	DropLength: number
	-- The width of a rain streak or the diameter of a snow flake, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	DropWidth: number
	-- How fast the drops fall, in metres per second: rain about 9, snow about 1. [All modes; Runtime|Test; pure/read; setter mutates]
	FallSpeed: number
	-- What falls: nothing, rain or snow. [All modes; Runtime|Test; pure/read; setter mutates]
	Precipitation: WeatherPrecipitation
	-- The share of the most drops (65,536) that fall round the camera, from none (0) to all (1). [All modes; Runtime|Test; pure/read; setter mutates]
	Rate: number
	-- Seeds where the drops and splashes fall, so a capture at one time is the same in every build. [All modes; Runtime|Test; pure/read; setter mutates]
	Seed: number
	-- The width of a splash's crown, in metres. [All modes; Runtime|Test; pure/read; setter mutates]
	SplashSize: number
	-- Whether rain splashes on the tops it lands on. [All modes; Runtime|Test; pure/read; setter mutates]
	Splashes: boolean
	-- How wet the surfaces facing up and open to the sky are, from dry (0) to soaked (1): they darken and gloss. Ramp it with the rain. [All modes; Runtime|Test; pure/read; setter mutates]
	Wetness: number
end

-- Makes the entity's Dynamic RigidBody a wheeled vehicle, driven by an engine through a transmission and differentials on the VehicleWheel entities below it; scripts or graphs set its Throttle, Steering, Brake and HandBrake every tick.
declare extern type WheeledVehicle with
	-- The anti-roll bars between pairs of wheels, at most eight. [All modes; Runtime|Test; pure/read; setter mutates]
	AntiRollBars: {{LeftWheel: Entity?, RightWheel: Entity?, Stiffness: number}}
	-- The brake pedal, from 0 to 1, on every wheel's MaxBrakeTorque. [All modes; Runtime|Test; pure/read; setter mutates]
	Brake: number
	-- Manual only: the clutch, from 0 (released) to 1 (engaged). [All modes; Runtime|Test; pure/read; setter mutates]
	Clutch: number
	-- Auto: how long the clutch takes to engage after a gear change. [All modes; Runtime|Test; pure/read; setter mutates]
	ClutchReleaseTime: number
	-- How strongly the engaged clutch couples the engine to the wheels, above 0. [All modes; Runtime|Test; pure/read; setter mutates]
	ClutchStrength: number
	-- Between the differentials: 0 open, else above 1, the largest ratio of the fastest differential's speed to the slowest's. [All modes; Runtime|Test; pure/read; setter mutates]
	DifferentialLimitedSlipRatio: number
	-- The differentials the engine drives wheels through, at most eight, at least one naming a wheel; a vehicle that drives none (a trailer) has one, in Manual at Gear 0. [All modes; Runtime|Test; pure/read; setter mutates]
	Differentials: {{LeftWheel: Entity?, RightWheel: Entity?, Ratio: number, LeftRightSplit: number, LimitedSlipRatio: number, EngineTorqueRatio: number}}
	-- How quickly the engine slows down by itself, per second. [All modes; Runtime|Test; pure/read; setter mutates]
	EngineDamping: number
	-- The moment of inertia of the engine's turning parts. [All modes; Runtime|Test; pure/read; setter mutates]
	EngineInertia: number
	-- Manual only: the selected gear, negative for a reverse gear and 0 for neutral, clamped to the gears the vehicle has. [All modes; Runtime|Test; pure/read; setter mutates]
	Gear: number
	-- The forward gears' ratios of the engine's rotation over the gear box's, each above 0, first gear first: one to eight gears. [All modes; Runtime|Test; pure/read; setter mutates]
	GearRatios: {number}
	-- The engine's revolutions per minute after the last physics step, between MinRpm and MaxRpm. [All modes; Runtime|Test; pure/read]
	GetEngineRpm: (self: WheeledVehicle) -> number
	-- The gear the transmission is in after the last physics step: 1 and up forward, -1 and down reverse, 0 neutral. In Manual it follows Gear (clamped to the ratios); in Auto the transmission chooses it. [All modes; Runtime|Test; pure/read]
	GetGear: (self: WheeledVehicle) -> number
	-- The body's speed along its forward (local -Z) in metres per second after the last physics step, negative while it rolls backward. [All modes; Runtime|Test; pure/read]
	GetSpeed: (self: WheeledVehicle) -> number
	-- The hand brake, from 0 to 1, on every wheel's MaxHandBrakeTorque. [All modes; Runtime|Test; pure/read; setter mutates]
	HandBrake: number
	-- Whether a gear change is in progress after the last physics step (an Auto shift's SwitchTime and ClutchReleaseTime). [All modes; Runtime|Test; pure/read]
	IsShifting: (self: WheeledVehicle) -> boolean
	-- How far the vehicle may tilt from upright, in degrees, before it is held there; 180 never holds it. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxPitchRollAngle: number
	-- The engine's largest RPM, which it never exceeds. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxRpm: number
	-- The engine's largest torque, in newton metres, which TorqueCurve scales by its RPM. [All modes; Runtime|Test; pure/read; setter mutates]
	MaxTorque: number
	-- The engine's idle RPM, the least it turns at; at most MaxRpm. [All modes; Runtime|Test; pure/read; setter mutates]
	MinRpm: number
	-- The reverse gears' ratios, each below 0: at most eight; none, and an Auto vehicle never reverses. [All modes; Runtime|Test; pure/read; setter mutates]
	ReverseGearRatios: {number}
	-- Auto: the RPM below which it shifts down; above 0. [All modes; Runtime|Test; pure/read; setter mutates]
	ShiftDownRpm: number
	-- Auto: the RPM above which it shifts up; above ShiftDownRpm and below MaxRpm. [All modes; Runtime|Test; pure/read; setter mutates]
	ShiftUpRpm: number
	-- The steering, from -1 (full left lock) to 1 (full right lock). [All modes; Runtime|Test; pure/read; setter mutates]
	Steering: number
	-- Auto: the least time between two gear changes, in seconds. [All modes; Runtime|Test; pure/read; setter mutates]
	SwitchLatency: number
	-- Auto: how long a gear change takes, in seconds. [All modes; Runtime|Test; pure/read; setter mutates]
	SwitchTime: number
	-- The accelerator, from -1 to 1. In Auto a negative Throttle reverses (with a reverse gear); in Manual it counts from 0 to 1 and the Gear gives the direction. Applies at the next physics step. [All modes; Runtime|Test; pure/read; setter mutates]
	Throttle: number
	-- The fraction of MaxTorque by the engine's RPM over MaxRpm (X from 0 to 1, at most eight keys). The torque at X = 1 stays in force at MaxRpm, so a curve that falls to 0 there is a rev limiter, which caps the speed in each gear. [All modes; Runtime|Test; pure/read; setter mutates]
	TorqueCurve: {{X: number, Y: number}}
	-- Whether the gears change by themselves (Auto) or as Gear says (Manual). [All modes; Runtime|Test; pure/read; setter mutates]
	Transmission: VehicleTransmissionMode
	-- How the wheels find the ground under them. [All modes; Runtime|Test; pure/read; setter mutates]
	WheelCast: VehicleWheelCast
end

-- The scene's wind (one per scene): it bends, sways and flutters the meshes whose material has wind enabled, and scripts read it with Wind:Sample.
declare extern type Wind with
	-- Where the wind blows, in world axes; only its horizontal part (X and Z) counts, normalized, and it must not be zero. [All modes; Runtime|Test; pure/read; setter mutates]
	Direction: vector
	-- How many gusts pass a point each second; they travel with the wind, so their wavelength is Strength / GustFrequency. 0 holds the gusts still. [All modes; Runtime|Test; pure/read; setter mutates]
	GustFrequency: number
	-- The speed gusts add to Strength at their peak, in metres per second. [All modes; Runtime|Test; pure/read; setter mutates]
	GustStrength: number
	-- Read the wind's velocity, in metres per second, at the world point position and the world time in seconds (the world's clock, Time.GetTime, when time is nil): the steady Strength along the horizontal Direction plus the gusts, which travel with the wind, and Turbulence's sideways part. The same bits in every configuration, so gameplay may use it. [All modes; Runtime|Test; pure/read]
	Sample: (self: Wind, position: vector, time: number?) -> vector
	-- The steady wind speed, in metres per second; a gale is about 20. [All modes; Runtime|Test; pure/read; setter mutates]
	Strength: number
	-- How much the gusts vary across positions and turn the wind sideways: 0 blows straight and in step everywhere, 1 is most unsteady. [All modes; Runtime|Test; pure/read; setter mutates]
	Turbulence: number
end

-- Application identity, window state and deferred quit requests.
declare Application: {
	-- Returns the video modes of the monitor the game's window is on, sorted by width, height and refresh rate: the resolutions Exclusive mode takes. Empty where display settings do nothing: the editor, headless runs, test runs, replays, recordings and lockstep sessions, and on Linux and macOS. [All modes; Runtime|Test; pure/read]
	GetDisplayModes: () -> {DisplayMode},
	-- Returns the display settings in force: the window mode, the window's size in screen units (the video mode's in the full-screen modes; its last size while the window is minimized), the refresh rate of a full-screen mode (0 windowed) and VSync. Where display settings do nothing it returns the session's view as a Windowed window with the project's Window.VSync. [All modes; Runtime|Test; pure/read]
	GetDisplaySettings: () -> DisplaySettings,
	-- Returns the game's version: the project's Export.Version in the editor (Development true, Label ""), what the export stamped in an exported game (its label, Development false), with the engine version and the running binary's build id. A pure read in every phase. It is never in the state hash; Build changes with every commit, so never keep it in hashed state. Show the version through UiText:SetPresentationText (a UiText's Text is hashed). A replay (format 6) pins Version, Label, Development and EngineVersion to its recording's in every playback, never Build, so saving the version is safe: the replay verifies after an Export.Version bump and in every export. [All modes; Runtime|Test; pure/read]
	GetGameVersion: () -> GameVersion,
	-- Returns the host platform name. [All modes; Runtime|Test; pure/read]
	GetPlatform: () -> string,
	-- Returns the performance readout, in every configuration, Dist included: the frame loop's Fps and CPU frame time in milliseconds; the game view's last rendered frame (RenderAvailable; its GPU time summed over the passes with a GPU sample, GpuAvailable; the lights it shaded, VisibleLights at most MaxShadedLights, the cap it rendered with, DroppedLights beyond it, ShadowedLights the shadowed spot and point lights, CachedPointShadows and CachedSpotShadows those whose shadow maps it reused; its DrawCalls and Triangles; SkinnedMeshes, the meshes with a skin it deformed; and the area the SSR trace covered in the last completed frame that traced, SsrTiles, SsrTracedTiles and SsrTracedPixels; and PlanarReflections, the planar reflections it drew, DroppedPlanarReflections those past the cap of 4 or whose GPU objects, or the view's probe constants, could not be created; SkyUpdates, 1 when it regenerated its Sky's image-based light, else 0; LodCrossFades, the mesh items it drew cross-fading two levels of detail, DistanceCulledMeshes those beyond their RenderDistance's CullDistance; WaterSurfaces, the water surfaces it drew; FoliageInstances, the scatter's instances in its frame, FoliageInstancesVisible those it drew; and TextureViews, the texture views (cameras with a CameraTarget a drawn UiRawImage shows) it rendered, DroppedTextureViews those it could not render, past the cap of 4 or whose renderer or image could not be created (a texture view waiting for its UpdateInterval is in neither)), all 0 without a renderer; and the session's live Particles, its physics Bodies and ActiveBodies (both worlds), its Entities and the script heap in bytes; and the static scenery's counters: TransformsUpdated, the world matrices the last tick recomputed (the subtrees of the transforms written, physics' write-back of awake or parented dynamic bodies and of characters included; 0 for a tick that writes no transform), EntitiesVisited, the entities its per-tick passes visited (body owners, characters, scripted entities, audio sources, animators, emitters and UI trees, never static scenery), StaticCellRebuilds, the static cells its frame phase's extraction rebuilt (an editor view's extraction never counts), StaticItems, the static items of the last extraction's set (these four in every mode), and StaticCellsVisible, the static cells the game view's camera did not cull whole (0 without a renderer); and the sub-scenes' SubScenesLoaded, the SubScene anchors whose island is Loaded, and SubSceneEntities, the entities those islands' placements created (both in every mode); and the process's memory and audio as stats.get reads them, in every host: ProcessHeapBytes, the committed bytes of the heap the C runtime allocates from (stats.get's processHeapCommittedBytes), ProcessHeapAvailable false and the bytes 0 where the platform has no measure (Linux and macOS) or the query fails, and Voices, the audio engine's live voices, playing or paused (stats.get's voices; 0 without an audio engine); and the island streaming's PhysicsCompositions, the physics compositions the session's scene caused since it started, the setup's included (an entity turned off and on within a tick, or a physics field written with its own value, composes none; deterministic), SubScenesPreparing, the SubScene anchors Preparing (deterministic), SubSceneStalls, the activations of the current scene that waited for their preparation (0 when ActivationDelayTicks covers it), SubSceneStallMilliseconds, the longest such wait in milliseconds, and ReleasedAssets, the assets the session released since it started (those only unloaded islands loaded, released between frames: wait for it frame by frame, never by time). Frame-paced, like ParticleEmitter:GetParticleCount: a fixed-step gameplay callback (OnFixedUpdate, a task, a physics, animation or UI event) raises an error; read it in OnUpdate, OnLateUpdate or a test case, and never keep it in hashed state. An edit-scene evaluation, which has no play session, raises. [All modes; Runtime|Test; pure/read]
	GetStats: () -> PerformanceStats,
	-- Returns the running engine version; in a replay's playback (format 6) the engine version its recording presented, which GetGameVersion().EngineVersion always equals. [All modes; Runtime|Test; pure/read]
	GetVersion: () -> string,
	-- Returns the size of the session's view in view coordinates as vector(width, height, 0): the game view's image in ordinary play, the project's Window.Width x Window.Height in lockstep, recording, replay and test sessions. [All modes; Runtime|Test; pure/read]
	GetWindowSize: () -> vector,
	-- True in the editor; false in the standalone Runtime. Gameplay that branches on it splits the editor's and the export's state hashes, which the games suite compares. [All modes; Runtime|Test; pure/read]
	IsEditor: () -> boolean,
	-- Returns the current native-window focus state. Nondeterministic: it follows the host window in every session, lockstep, recording, replay and test sessions included, so never base gameplay on it. [All modes; Runtime|Test; pure/read]
	IsFocused: () -> boolean,
	-- Returns whether the host has no native window. [All modes; Runtime|Test; pure/read]
	IsHeadless: () -> boolean,
	-- Requests exit (default 0): stops editor Play, exits Runtime, or records quit and ends the current test suite. Never destroys the executing VM inline. [All modes; Runtime|Test; mutates]
	Quit: (exitCode: number?) -> (),
	-- Requests display settings for the next frame boundary (a member left out keeps its value in force, so a later request in the same frame replaces an earlier one: give every member that should change): Windowed takes Width x Height; Borderless covers the monitor at its current mode; Exclusive switches the monitor to one of GetDisplayModes(). The Runtime keeps the choice in user://Display.json and applies it at the next start, before its window shows. Returns true when the request was accepted, or false and the reason where display settings do nothing (the editor, headless runs, test runs, replays, recordings, lockstep sessions, Linux and macOS), so they never touch the project's Window settings or the state hash. An unknown mode, a Width or Height outside 1 to 16384 or a RefreshRate over 1000 raises an error wherever the call is made, and in the Runtime so does an Exclusive mode the monitor does not list. [All modes; Runtime|Test; mutates]
	SetDisplaySettings: (settings: DisplaySettingsRequest) -> (boolean, string?),
}

-- Resolves and loads project or built-in assets through the active asset manager.
declare Assets: {
	-- Returns the readable reference path, or an empty string for an unknown handle. [All modes; Runtime|Test; pure/read]
	GetPath: (asset: AssetRef) -> string,
	-- Returns the asset type name, or None for an unknown handle. [All modes; Runtime|Test; pure/read]
	GetType: (asset: AssetRef) -> string,
	-- Returns whether the handle is currently registered; nil is false. [All modes; Runtime|Test; pure/read]
	IsValid: (asset: AssetRef?) -> boolean,
	-- Loads a path or hexadecimal reference; missing references return nil and loading failures raise a located error. The import of an asset that is not cached yet does not count toward the callback budget. [All modes; Runtime|Test; pure/read]
	Load: (reference: string) -> AssetRef?,
}

-- Session-scoped mixing, one-shot playback, the session's music and sound through walls.
declare Audio: {
	-- How audible a sound at from is at the listener, 0 to 1 (subtitles shown, faded or "[muffled voices]"): Audio.GetPropagation's gain times the distance law of source's AudioSource, else from's when it is an entity with one, else the default (Inverse, 1 to 50 m); a non-spatial source is 1. listener replaces the listener as GetPropagation's to does. Deterministic in OnFixedUpdate under GetPropagation's condition; works without an audio engine; raises as GetPropagation does. [All modes; Runtime|Test; pure/read]
	GetAudibility: (from: Entity | vector, source: Entity?, listener: vector?) -> number,
	-- Read the filter the session's group goes to, as scripts last asked for it (never a ramp's progress, so it reads the same in every run); both cutoffs 0, the default mix, in a play session without audio. [All modes; Runtime|Test; pure/read]
	GetGroupFilter: (group: AudioGroup) -> AudioFilter,
	-- Read the pitch the session's group goes to, as scripts last asked for it (never a ramp's progress, so it reads the same in every run); 1, the default mix, in a play session without audio. [All modes; Runtime|Test; pure/read]
	GetGroupPitch: (group: AudioGroup) -> number,
	-- Read the session group's reverb send; the default mix's in a play session without audio. [All modes; Runtime|Test; pure/read]
	GetGroupSend: (group: AudioGroup) -> number,
	-- Read the session group gain; 1, the default mix, in a play session without audio. [All modes; Runtime|Test; pure/read]
	GetGroupVolume: (group: AudioGroup) -> number,
	-- Returns the session's music as scripts last asked for it with Audio.PlayMusic (its clip, intro, Volume, Loop and Pitch), or nil before the first PlayMusic and after StopMusic. It never reports the voice's progress, so it reads the same in live play, lockstep, test runs and replays, with or without audio. Raises "audio is unavailable" outside a play session. [All modes; Runtime|Test; pure/read]
	GetMusic: () -> MusicState?,
	-- How a sound at from (an Entity's simulation position, its own colliders left out, or a point) reaches to (nil: the listener, the primary AudioListener's entity, else the primary camera's, at its simulation position): straight through the physics colliders between, each muffling by its AudioOccluder, its layer's material or the project's Audio.Occlusion.Default, or round through open AudioPortals from AudioRoom to AudioRoom, whichever is louder. It reads the simulation's transforms and the physics world as the last step left it, so called from OnFixedUpdate it is the same in every configuration and frame rate, provided the listener is simulation state too (an AudioListener moved only in the fixed step, or the player's position passed as to). The from entity's and the listener's own colliders never occlude them, but any other entity's does, the one a point lies inside included (a listener camera inside its player's body: keep the AudioListener outside colliders, or pass to). It describes the project's model whether or not voices are occluded (Audio.Occlusion.Enabled). Works without an audio engine; raises for a point that is not finite or out of the physics range, and "audio is unavailable" outside a play session. [All modes; Runtime|Test; pure/read]
	GetPropagation: (from: Entity | vector, to: vector?) -> AudioPropagation,
	-- Plays clip as the session's music: non-spatial, in the Music group, at music priority (effects never steal it), owned by the play session, so it plays on through Scene.Load and Scene.Reload. With no music playing, clip starts, its level rising from 0 to Volume over FadeSeconds. When clip is the music already playing, its voice is kept, never restarted: its level fades from where it is to Volume (which also ducks it) and Loop is applied, so every scene of a chain calls PlayMusic with its track and the track goes on through each doorway. Another clip crossfades over FadeSeconds: the playing voice fades out and stops while clip fades in, and a clip still fading out is taken back and fades up again. At most 4 music voices play at once (the current one and those still fading out; the oldest fading one stops first). A clip played once (Loop false) stays the session's music until StopMusic or another PlayMusic, and starts again when asked for after it ended. With Intro, a voice that starts plays the intro once, then the clip from the first frame after the intro's last, sample-accurate, Loop looping the clip (an opening and its loop as two files); the intro matters only when a voice starts, and a missing one plays the clip alone. Fades follow the voice's mixed frames: simulation time in lockstep, test runs and replays. Callable in every callback, phase and test case; the engine's own failures (a voice pool full of higher-priority voices) are logged, not raised; a session without audio (a test run's discovery of its suites) records the request and plays nothing. Raises for a nil clip, an unknown option or one out of range, an intro whose sample rate, channel count or sample format differs from the clip's (a sound effect and an imported file never chain), and "audio is unavailable" outside a play session (edit evaluations). [All modes; Runtime|Test; mutates]
	PlayMusic: (clip: AssetRef, options: MusicOptions?) -> (),
	-- Play a non-spatial one-shot when position is nil, otherwise spatial; volume defaults 1 and group Sfx; options sets its pitch, occlusion, filter and reverb send (the bell's last stroke slow and low: {Pitch = 0.5}; a chime heard through the inn's walls: {Occluded = true}). At most 1024 one-shots start per frame; a later call in the frame raises an error. Raises for an unknown option or one out of range. A play session without audio (a test run's discovery of its suites) checks the call and plays nothing. [All modes; Runtime|Test; mutates]
	PlayOneShot: (clip: AssetRef, position: vector?, volume: number?, group: AudioGroup?, options: OneShotOptions?) -> (),
	-- Filter the session's group, its reverb send included: a low-pass (LowPass, Hz) and a high-pass (HighPass, Hz), each off when nil or 0, reached over filter.Seconds (default 0, at once): the world under water or behind a pause menu (Time.PauseWorld("Finish") with a low-pass on Sfx and Ambience). The mix is the session's: it holds through Scene.Load and Scene.Reload, every session starts with every filter off, and the prior mix is restored when the audio system stops. Raises for an unknown key or a value out of range; a play session without audio checks the call and ignores it. [All modes; Runtime|Test; mutates]
	SetGroupFilter: (group: AudioGroup, filter: AudioFilterOptions) -> (),
	-- Set the session group's pitch, a multiplier of every voice of the group (0.01 to 16; a voice plays at its own pitch times its group's, at most 16), reached linearly over seconds (0 to 60; default 0, at once): every group sinking to a quarter over three seconds as the world winds down, beside Time.SetTimeScale, which never moves audio by itself. A pitch never reaches 0: hold the voices that must fall silent with Time.PauseWorld. The mix is the session's, as SetGroupFilter's: it holds through Scene.Load and Scene.Reload, a ramp in progress included, every session starts at 1, and the prior mix is restored when the audio system stops. Ramps follow the mixed frames: simulation time in lockstep, test runs and replays. Raises for a value out of range; a play session without audio checks the call and ignores it. [All modes; Runtime|Test; mutates]
	SetGroupPitch: (group: AudioGroup, pitch: number, seconds: number?) -> (),
	-- Set how much of the session's group reaches the listener's reverb, 0 to 1 (an AudioSourceEffects' ReverbSend scales its source's share); the default mix sends Sfx and Ambience at 1, Music and Ui at 0. The mix is the session's, as SetGroupFilter's. A play session without audio checks the call and ignores it. [All modes; Runtime|Test; mutates]
	SetGroupSend: (group: AudioGroup, level: number) -> (),
	-- Set nonnegative session group gain; the prior mix is restored when the audio system stops. A play session without audio checks the call and ignores it. [All modes; Runtime|Test; mutates]
	SetGroupVolume: (group: AudioGroup, volume: number) -> (),
	-- Fades the session's music out over fadeSeconds (0 to 60; default 0, at once) and stops it; Audio.GetMusic returns nil from then on. Does nothing without music. Raises for a fade out of range and "audio is unavailable" outside a play session. [All modes; Runtime|Test; mutates]
	StopMusic: (fadeSeconds: number?) -> (),
}

-- Depth-tested world-space debug primitives with white color and one-extraction duration by default.
declare Debug: {
	-- Pauses editor Play; Runtime does nothing; test runs count the call without pausing in every mode. [All modes; Runtime|Test; mutates]
	Break: () -> (),
	-- Adds an arrow with a 0.1 metre head. [All modes; Runtime|Test; mutates]
	DrawArrow: (from: vector, to: vector, color: Color?, duration: number?) -> (),
	-- Adds a box with positive half extents and a normalized rotation, identity by default. [All modes; Runtime|Test; mutates]
	DrawBox: (center: vector, halfExtents: vector, rotation: Quat?, color: Color?, duration: number?) -> (),
	-- Adds a line segment; duration is nonnegative simulation seconds. [All modes; Runtime|Test; mutates]
	DrawLine: (a: vector, b: vector, color: Color?, duration: number?) -> (),
	-- Adds a ray segment whose length is the nonzero direction vector's magnitude. [All modes; Runtime|Test; mutates]
	DrawRay: (origin: vector, direction: vector, color: Color?, duration: number?) -> (),
	-- Adds a sphere with positive radius. [All modes; Runtime|Test; mutates]
	DrawSphere: (center: vector, radius: number, color: Color?, duration: number?) -> (),
	-- Adds UTF-8 text of at most 1024 bytes at a world position with the default 16-pixel size. [All modes; Runtime|Test; mutates]
	DrawText: (position: vector, text: string, color: Color?, duration: number?) -> (),
}

-- Persistent behaviour field schemas.
declare Field: {
	-- Declare an empty array whose element keeps its complete nested field schema. [All modes; LoadTime|Runtime|Test; pure/read]
	Array: (element: FieldDescriptor) -> FieldDescriptor,
	-- Declare an asset reference restricted to the named AssetType (Scene, Prefab, Mesh, Material, Texture, Environment, AudioClip for imported audio and .sfx sound effects, Script, Font, Replay, SpriteSheet, Tilemap, StringTable, Skeleton, AnimationClip, IrradianceVolume, Lut, Heightfield, NavMesh or Foliage), with a null default; any other name fails the import. [All modes; LoadTime|Runtime|Test; pure/read]
	Asset: (type: string) -> FieldDescriptor,
	-- Declare a boolean; the omitted default is false. [All modes; LoadTime|Runtime|Test; pure/read]
	Bool: (default: boolean?, options: FieldOptions?) -> FieldDescriptor,
	-- Declare a linear RGBA color; the omitted default is white. [All modes; LoadTime|Runtime|Test; pure/read]
	Color: (default: Color?, options: FieldOptions?) -> FieldDescriptor,
	-- Declare an Entity reference with a null default. [All modes; LoadTime|Runtime|Test; pure/read]
	Entity: () -> FieldDescriptor,
	-- Declare ordered unique string choices; the omitted default is the first choice. [All modes; LoadTime|Runtime|Test; pure/read]
	Enum: (values: {string}, default: string?) -> FieldDescriptor,
	-- Declare an exact signed 32-bit integer; the omitted default is zero. [All modes; LoadTime|Runtime|Test; pure/read]
	Integer: (default: number?, options: FieldOptions?) -> FieldDescriptor,
	-- Declare a finite f32 number; the omitted default is zero. [All modes; LoadTime|Runtime|Test; pure/read]
	Number: (default: number?, options: FieldOptions?) -> FieldDescriptor,
	-- Declare a finite nonzero quaternion; the omitted default is identity. [All modes; LoadTime|Runtime|Test; pure/read]
	Quat: (default: Quat?, options: FieldOptions?) -> FieldDescriptor,
	-- Declare a string; the omitted default is empty. [All modes; LoadTime|Runtime|Test; pure/read]
	String: (default: string?, options: FieldOptions?) -> FieldDescriptor,
	-- Declare a native three-component vector; the omitted default is zero. [All modes; LoadTime|Runtime|Test; pure/read]
	Vector: (default: vector?, options: FieldOptions?) -> FieldDescriptor,
}

-- Queries the current step or frame latch, including injected input; gamepad indexes are zero-based.
declare Input: {
	-- Returns the names of the actions other than except whose bindings in force use the control binding ("Key.F", "Gamepad.LeftTrigger"), sorted byte-wise: the conflicts a controls menu reports before a rebinding. A trigger counts both as a button and as an Axis action's Gamepad. A binding that does not parse or an unknown except raises. [All modes; Runtime|Test; pure/read]
	FindBindingConflicts: (binding: string, except: string?) -> {string},
	-- Returns the project's input action names, sorted byte-wise. [All modes; Runtime|Test; pure/read]
	GetActions: () -> {string},
	-- Returns a configured action's combined axis value. [All modes; Runtime|Test; pure/read]
	GetAxis: (name: string) -> number,
	-- Returns the bindings in force of the action name, the player's rebinding or the project's, by canonical binding name; an unknown name raises INPUT_UNKNOWN_ACTION. [All modes; Runtime|Test; pure/read]
	GetBindings: (name: string) -> InputBindings,
	-- Returns why the player's bindings, or an action in them, were not applied when the session started (a file that does not read, an action the game no longer has or of another type, a binding that no longer parses); nil when every one applied, and in test runs, replays, recordings and lockstep sessions. [All modes; Runtime|Test; pure/read]
	GetBindingsLoadError: () -> string?,
	-- Returns the canonical cursor mode name. [All modes; Runtime|Test; pure/read]
	GetCursorMode: () -> CursorMode,
	-- Returns an engine-convention axis, or zero for a disconnected pad. [All modes; Runtime|Test; pure/read]
	GetGamepadAxis: (index: number, axis: GamepadAxis) -> number,
	-- Returns gamepad index's running rumble request, with the seconds it has left, or nil. Frame-paced: OnUpdate, OnLateUpdate, test cases and evaluations read it, and a fixed-step callback raises an error. [All modes; Runtime|Test; pure/read]
	GetGamepadRumble: (index: number) -> GamepadRumble?,
	-- Returns accumulated cursor movement in this phase. [All modes; Runtime|Test; pure/read]
	GetMouseDelta: () -> vector,
	-- Returns the cursor position in view coordinates as vector(x, y, 0): the pixels of the session's view, origin top-left (the game view's image in ordinary play, the project's Window.Width x Window.Height in lockstep, recording, replay and test sessions). [All modes; Runtime|Test; pure/read]
	GetMousePosition: () -> vector,
	-- Returns the binding name of the first control pressed in this phase's view, of device only when given, or nil: keys, then mouse buttons, gamepad buttons and triggers by their press edge, then a stick axis held at 0.5 or more. A "press a key" row reads it in the fixed step from the tick after the one that opened it, so the press that opened it is not captured. [All modes; Runtime|Test; pure/read]
	GetPressedControl: (device: InputDevice?) -> string?,
	-- Returns accumulated scroll, right-positive and up-positive. [All modes; Runtime|Test; pure/read]
	GetScrollDelta: () -> vector,
	-- Returns the characters typed in the latched view as UTF-8: in the fixed step (OnFixedUpdate, tasks, physics and UI callbacks) the tick's committed characters, in the frame phase (OnUpdate, OnLateUpdate) those of every tick since the previous frame; empty when none were typed. [All modes; Runtime|Test; pure/read]
	GetText: () -> string,
	-- Returns a configured action's held state; an unknown name raises INPUT_UNKNOWN_ACTION. [All modes; Runtime|Test; pure/read]
	IsActionDown: (name: string) -> boolean,
	-- Returns whether a configured action was pressed since the previous latch of the current phase: in OnFixedUpdate since the previous tick, in OnUpdate and OnLateUpdate since the previous frame. A press and release between two ticks reports both edges with IsActionDown false, and a frame that runs several ticks reports the edge on its first tick only; an unknown name raises INPUT_UNKNOWN_ACTION. [All modes; Runtime|Test; pure/read]
	IsActionPressed: (name: string) -> boolean,
	-- Returns whether a configured action was released since the previous latch of the current phase: in OnFixedUpdate since the previous tick, in OnUpdate and OnLateUpdate since the previous frame. A press and release between two ticks reports both edges with IsActionDown false, and a frame that runs several ticks reports the edge on its first tick only; an unknown name raises INPUT_UNKNOWN_ACTION. [All modes; Runtime|Test; pure/read]
	IsActionReleased: (name: string) -> boolean,
	-- Returns a gamepad button's held state. [All modes; Runtime|Test; pure/read]
	IsGamepadButtonDown: (index: number, button: GamepadButton) -> boolean,
	-- Returns whether gamepad 0 through 3 is connected. [All modes; Runtime|Test; pure/read]
	IsGamepadConnected: (index: number) -> boolean,
	-- Returns whether gamepad index can rumble in this session: an Xbox-compatible pad on Windows, in live play; a request reaches its motors while the Runtime's window has focus, and in editor play while the Game view holds input. False in every test run, replay, recording and lockstep session, so a fixed-step branch on it replays alike. [All modes; Runtime|Test; pure/read]
	IsGamepadRumbleSupported: (index: number) -> boolean,
	-- Returns the held key state in this phase. [All modes; Runtime|Test; pure/read]
	IsKeyDown: (key: Key) -> boolean,
	-- Returns this phase's press edge; repeated keys do not add an edge. [All modes; Runtime|Test; pure/read]
	IsKeyPressed: (key: Key) -> boolean,
	-- Returns this phase's release edge. [All modes; Runtime|Test; pure/read]
	IsKeyReleased: (key: Key) -> boolean,
	-- Returns the held mouse-button state. [All modes; Runtime|Test; pure/read]
	IsMouseButtonDown: (button: MouseButton) -> boolean,
	-- Returns this phase's mouse-button press edge. [All modes; Runtime|Test; pure/read]
	IsMouseButtonPressed: (button: MouseButton) -> boolean,
	-- Returns this phase's mouse-button release edge. [All modes; Runtime|Test; pure/read]
	IsMouseButtonReleased: (button: MouseButton) -> boolean,
	-- Posts the frame-time signal name (1 to 64 bytes of UTF-8) for the next fixed step, where Input.WasSignalled reads it: a decision taken on frame-paced observations (ending a run whose frame time stays over a budget) recorded as input, so input.record records it and a replay plays it back. Returns whether the session takes live signals: ordinary play and recordings do; replays, test runs and lockstep sessions ignore them (false) and take only played-back signals and those Test.InjectSignal or input.inject injects. A name already posted for the same tick counts once; a tick takes at most 64 distinct signals. A fixed-step gameplay callback raises an error: it decides deterministically and acts directly. [All modes; Runtime|Test; mutates]
	PostSignal: (name: string) -> boolean,
	-- Gives the action name, or every action when name is nil, the project's bindings again, at once and with SetBindings' rules: an unknown name raises, and gameplay resets in the fixed step. [All modes; Runtime|Test; mutates]
	ResetBindings: (name: string?) -> (),
	-- Keeps the player's bindings, the actions rebound away from the project's, for the next launch: the windowed Runtime writes them to user://Input.json and applies them when it next starts. Returns true, or false and the reason where nothing is kept (editor play, which keeps a rebinding for its session, and headless runs). Test runs, replays, recordings and lockstep sessions return true and write nothing, and never start with the player's bindings, so replays stay valid. [All modes; Runtime|Test; mutates]
	SaveBindings: () -> (boolean, string?),
	-- Rebinds the action name at once: the members bindings gives replace those in force, and the action keeps its type. The action reports no press or release from its bindings until the next tick (the frame view: until the next frame without an earlier tick's edges), so the key that chose a binding does not also press the action. An unknown action, an unknown or misplaced binding (a stick axis among keys and buttons, a button as Gamepad), the other type's members or a list of more than 32 names raises and changes nothing. A rebinding changes what the fixed step reads, so gameplay makes it in OnFixedUpdate, a task or a UI event, where a recording replays it, and OnUpdate or OnLateUpdate raises. Input.SaveBindings keeps it for the next launch. [All modes; Runtime|Test; mutates]
	SetBindings: (name: string, bindings: InputBindingsRequest) -> (),
	-- Changes cursor visibility/capture; refused during read-only evaluation. [All modes; Runtime|Test; mutates]
	SetCursorMode: (mode: CursorMode) -> (),
	-- Rumbles gamepad index (0 to 3, connected or not): its low-frequency (left) and high-frequency (right) motors at low and high, each 0 to 1, for duration seconds (more than 0, at most 10), counted in the session's ticks (rounded to the nearest, at least one tick after the fixed step it is made in) in the frame phase: a request made in OnFixedUpdate counts that tick, one made between frames the next. A request replaces the pad's; a world pause taking effect, a session pause and the session's end stop it. A request made in the tick that calls Time.PauseWorld is ended when the pause takes effect at the next step, after one frame; a pause menu's feedback is requested once the pause is in force (from OnUpdate, a UI event or a later tick), and runs while the world is paused. Presentation only: the request is kept in every session and read back by Input.GetGamepadRumble, but only live play drives a pad (the Runtime, and editor play while the Game view holds input), only Xbox-compatible pads on Windows, and it returns nothing, so no gameplay branches on the hardware. Refresh short requests from the fixed step (a landing's thump) rather than holding long ones. [All modes; Runtime|Test; mutates]
	SetGamepadRumble: (index: number, low: number, high: number, duration: number) -> (),
	-- Ends gamepad index's rumble request, or every pad's when index is nil. [All modes; Runtime|Test; mutates]
	StopGamepadRumble: (index: number?) -> (),
	-- Returns whether the signal name was latched: in the fixed step (OnFixedUpdate, tasks, physics and UI callbacks) by this tick, in the frame phase (OnUpdate, OnLateUpdate) by any tick since the previous frame. [All modes; Runtime|Test; pure/read]
	WasSignalled: (name: string) -> boolean,
}

-- Localized strings from string tables (.stringtable assets) in the session's locale: a table's locale equal to it, else its language's, else the table's first (fallback) locale; an entry without a string for that locale gives the fallback's. A session starts in the project's Localization.Locale (or play.start's locale, the Runtime's --locale, a suite's Locale, a replay's header), and Loc.SetLocale changes it for the rest of the session.
declare Loc: {
	-- Returns the string of key in the locale. A key the table lacks, an asset that is not a string table, or a table that fails to load raises a located error naming them (with the closest keys as a hint). [All modes; Runtime|Test; pure/read]
	Get: (table: AssetRef, key: string) -> string,
	-- Returns every key of the string table, sorted by their bytes (not the file's order). An asset that is not a string table, or a table that fails to load, raises a located error naming it, as in Get. [All modes; Runtime|Test; pure/read]
	GetKeys: (table: AssetRef) -> {string},
	-- Returns the session's locale that lookups use: the one it started in, or the last Loc.SetLocale's; empty reads every table's fallback locale. [All modes; Runtime|Test; pure/read]
	GetLocale: () -> string,
	-- Returns the string table's locales in its order, its fallback locale first, such as for a language menu. An asset that is not a string table, or a table that fails to load, raises a located error naming it, as in Get. [All modes; Runtime|Test; pure/read]
	GetLocales: (table: AssetRef) -> {string},
	-- Returns whether the string table has the key. An asset that is not a string table, or a table that fails to load, raises a located error naming it, as in Get. [All modes; Runtime|Test; pure/read]
	Has: (table: AssetRef, key: string) -> boolean,
	-- Sets the session's locale, which Get and GetLocale read from the next call and which lasts through Scene.Load and Scene.Reload: empty (every table's fallback) or a tag such as de, ar or pt-BR, else a located error. Before it returns, OnLocaleChanged(locale, previous) reaches every started behaviour that defines it, in execution order; the locale in force changes nothing, and a call inside OnLocaleChanged raises. A game restores its player's saved choice with it at startup. [All modes; Runtime|Test; mutates]
	SetLocale: (locale: string) -> (),
}

-- Script-channel logging with authored source, line, entity and simulation tick; arguments use tostring and tab separators. An entry keeps at most 8192 bytes (longer text is truncated and marked), and one VM writes at most 1024 entries per frame, dropping and counting the rest.
declare Log: {
	-- Writes an Error entry without throwing or disabling the script instance. [All modes; Runtime|Test; pure/read]
	Error: (...any) -> (),
	-- Writes an Info entry and captures evaluation output. The print global aliases this registered function. [All modes; Runtime|Test; pure/read]
	Info: (...any) -> (),
	-- Writes a Trace entry; compiled out of Dist. [All modes; Runtime|Test; pure/read]
	Trace: (...any) -> (),
	-- Writes a Warn entry without raising a script error. [All modes; Runtime|Test; pure/read]
	Warn: (...any) -> (),
}

-- Deterministic interpolation, smoothing and angle utilities. All arguments and results must be finite.
declare Math: {
	-- Compares within epsilon times max(1, abs(a), abs(b)); epsilon defaults to 0.000001 and must be nonnegative. [All modes; LoadTime|Runtime|Test; pure/read]
	Approximately: (a: number, b: number, epsilon: number?) -> boolean,
	-- Clamps to ordered inclusive bounds; vector bounds apply component-wise. Reversed bounds are errors. [All modes; LoadTime|Runtime|Test; pure/read]
	Clamp: ((value: number, minimum: number, maximum: number) -> number) & ((value: vector, minimum: vector, maximum: vector) -> vector),
	-- Clamps a number or every vector component to [0, 1]. [All modes; LoadTime|Runtime|Test; pure/read]
	Clamp01: ((value: number) -> number) & ((value: vector) -> vector),
	-- Multiplier from degrees to radians. [All modes; LoadTime|Runtime|Test; pure/read]
	Deg2Rad: number,
	-- Returns the shortest signed difference in degrees in (-180, 180], choosing +180 for a half turn. [All modes; LoadTime|Runtime|Test; pure/read]
	DeltaAngle: (current: number, target: number) -> number,
	-- Returns the clamped [0, 1] fraction along a to b, including descending intervals; equal endpoints return zero. [All modes; LoadTime|Runtime|Test; pure/read]
	InverseLerp: (a: number, b: number, value: number) -> number,
	-- Interpolates with t clamped to [0, 1]; t=0 returns a and t=1 returns b. [All modes; LoadTime|Runtime|Test; pure/read]
	Lerp: ((a: number, b: number, t: number) -> number) & ((a: vector, b: vector, t: number) -> vector),
	-- Follows the shortest angular path in degrees with t clamped to [0, 1]; preserves current's full turns. [All modes; LoadTime|Runtime|Test; pure/read]
	LerpAngle: (current: number, target: number, t: number) -> number,
	-- Moves at most nonnegative maxDelta toward target without overshooting; vectors use Euclidean distance. [All modes; LoadTime|Runtime|Test; pure/read]
	MoveTowards: ((current: number, target: number, maxDelta: number) -> number) & ((current: vector, target: vector, maxDelta: number) -> vector),
	-- Pi, rounded to engine float precision. [All modes; LoadTime|Runtime|Test; pure/read]
	Pi: number,
	-- Reflects a repeating value into [0, length] with period 2*length; length must be positive. [All modes; LoadTime|Runtime|Test; pure/read]
	PingPong: (value: number, length: number) -> number,
	-- Multiplier from radians to degrees. [All modes; LoadTime|Runtime|Test; pure/read]
	Rad2Deg: number,
	-- Maps the clamped fraction along a nonempty source interval to the target interval; either may descend. [All modes; LoadTime|Runtime|Test; pure/read]
	Remap: (value: number, sourceMinimum: number, sourceMaximum: number, targetMinimum: number, targetMaximum: number) -> number,
	-- Wraps either sign of value into [0, length); length must be positive. [All modes; LoadTime|Runtime|Test; pure/read]
	Repeat: (value: number, length: number) -> number,
	-- Returns -1, 0 or 1; both signed zeros return zero. [All modes; LoadTime|Runtime|Test; pure/read]
	Sign: (value: number) -> number,
	-- Exact critically damped spring step, component-wise for vectors, returning value and velocity without crossing the target. smoothTime must be positive (effective minimum 0.0001 seconds), dt nonnegative; zero dt preserves both inputs. [All modes; LoadTime|Runtime|Test; pure/read]
	SmoothDamp: ((current: number, target: number, velocity: number, smoothTime: number, dt: number) -> (number, number)) & ((current: vector, target: vector, velocity: vector, smoothTime: number, dt: number) -> (vector, vector)),
	-- Interpolates from a to b using 3t squared minus 2t cubed, with t clamped to [0, 1]. [All modes; LoadTime|Runtime|Test; pure/read]
	SmoothStep: (a: number, b: number, t: number) -> number,
}

-- Queries of the play session's baked navigation mesh (the scene's Navigation component), deterministic and usable in every callback.
declare Navigation: {
	-- The point of the agent type's surface nearest to position within maxDistance metres (default 2, at most 10,000), or nil; whatever the NavPassages' state (it refuses the passage keys). [All modes; Runtime|Test; pure/read]
	ClosestPoint: (position: vector, maxDistance: number?, agent: string?, options: NavigationQueryOptions?) -> vector?,
	-- Five values: the path's corners (at most 256) from from's point on the mesh to to's, whether it reaches to, the off-mesh links it crosses (nil when none), whether a cap cut it and the NavPassages it crosses (nil when none). A closed passage is a wall but to the options' keys; the ends are found whatever the passages' state, so a goal behind a closed one is unreachable (false, not cut; ask IsReachable first, which costs no search). An unreachable goal gives the partial path to the closest reachable point, not cut. The search visits the polygons of a tiled mesh's agent type it can reach (at most 65,535; 8,192 on a single-tile mesh baked before 0.10.0) and keeps a corridor of at most 4,096: a search that runs out ends at the polygon it reached nearest the goal, a longer corridor where it is cut, and a path at 256 corners; each reports that it does not reach to and that it was cut, so plan on from the path's end. With AroundObstacles the path goes round the scene's NavObstacles. nil, false, nil, false and nil when either end is more than 2 m from the mesh or the scene has no mesh. agent names an agent type of the Navigation component (default: its first). [All modes; Runtime|Test; pure/read]
	FindPath: (from: vector, to: vector, agent: string?, options: NavigationQueryOptions?) -> ({vector}?, boolean, {NavigationLinkCrossing}?, boolean, {NavigationPassageCrossing}?),
	-- The agent types of the scene's navigation mesh in its order, each as it was baked; empty when the scene has no mesh. [All modes; Runtime|Test; pure/read]
	GetAgentTypes: () -> {NavigationAgentType},
	-- Whether a NavPassage is open as the paths and the crowd see it: its Open, unless a Box NavObstacle covers a ClosedByObstacles passage, as the last NavigationAgents phase synced it (a write reaches it at the next fixed step's). nil for an entity the scene's mesh has no passage of. [All modes; Runtime|Test; pure/read]
	IsPassageOpen: (passage: Entity) -> boolean?,
	-- Whether the agent type can walk from from's point on the mesh to to's under the NavPassages' state and the options' keys, without a search (a walk of the mesh's reachability graph): a beat's precondition before FindPath. It agrees with FindPath's second value wherever no cap cuts the search. nil when either end is more than 2 m from the mesh or the scene has no mesh. [All modes; Runtime|Test; pure/read]
	IsReachable: (from: vector, to: vector, agent: string?, options: NavigationQueryOptions?) -> boolean?,
	-- A random point of the surface, uniform over its area: anywhere, or within radius metres (in XZ) of center on polygons reachable from it by walking, never across an off-mesh link. Draws from generator, or from the session's Random stream when omitted; nil, without a draw, when there is no area to draw from. [All modes; Runtime|Test; mutates]
	RandomPoint: (center: vector?, radius: number?, agent: string?, generator: RandomGenerator?, options: NavigationQueryOptions?) -> vector?,
	-- A straight walk along the surface from from's point on the mesh toward to's XZ: whether it is clear, where it stops and the blocking edge's normal; nil when from is more than 2 m from the mesh. [All modes; Runtime|Test; pure/read]
	Raycast: (from: vector, to: vector, agent: string?, options: NavigationQueryOptions?) -> NavigationRaycast?,
}

-- Photos the game takes for its player: the view rendered again at the end of the frame, written as a PNG file in the game's photo folder (user://Photos/ in a game, the project's Library/Photos/ in editor play and editor test runs) and shown in UI with UiRawImage:SetPresentationImage. Photos never reach the state hash or a recording.
declare Photos: {
	-- Deletes the saved photo named name and the image shown for it; returns whether there was one. Frame-paced: a fixed-step gameplay callback raises an error. [All modes; Runtime|Test; mutates]
	Delete: (name: string) -> boolean,
	-- Returns the state of this session's last photo named name (Pending, Saved or Failed), else Saved for a photo the folder holds, else nil; Failed and Unavailable come with the reason. A session that takes no photos (a replay, no renderer, a plain headless run, a read-only editor) reads Unavailable for every name. Frame-paced: a fixed-step gameplay callback raises an error. [All modes; Runtime|Test; pure/read]
	GetStatus: (name: string) -> (PhotoStatus?, string?),
	-- Returns the names of the saved photos, sorted by their bytes (none in a session that takes no photos). Frame-paced: a fixed-step gameplay callback raises an error. [All modes; Runtime|Test; pure/read]
	List: () -> {string},
	-- Takes a photo named name (1 to 64 bytes of letters, digits, underscores and hyphens; its file is <name>.png, replaced when present), captured at the end of this frame or a later one (one photo a frame, at most 4 waiting). It raises only for its arguments, so any callback may call it, the fixed step included: record the name in your game's state when you call it, and read its state with Photos.GetStatus. A full queue, a folder of 4096 photos or a name that differs from a saved photo's only in letter case reads Failed. [All modes; Runtime|Test; mutates]
	Take: (name: string, options: PhotoOptions?) -> (),
}

-- Queries and gravity for the active scene's physics system.
declare Physics: {
	-- World AABB of the body's complete compound, or nil if no body is owned. [All modes; Runtime|Test; pure/read]
	GetBodyBounds: (entity: Entity) -> (vector?, vector?),
	-- World AABB of this entity's collider sub-shapes, or nil if absent. [All modes; Runtime|Test; pure/read]
	GetColliderBounds: (entity: Entity) -> (vector?, vector?),
	-- Current world gravity. [All modes; Runtime|Test; pure/read]
	GetGravity: () -> vector,
	-- The friction, restitution and world-space surface velocity contacts with the entity's solid colliders use (of the velocity, its part along the surface alone), as its ColliderSurface holds them now (a write reaches contacts at the next physics step), or its body's material with no velocity; nil for nil, for a disabled entity and for one without a solid collider in a body (a character's capsule, triggers alone); a destroyed entity is an error. Physics.GetSurface(controller:GetGroundCollider()) reads what a character stands on, nil while it is in the air. With a world point on a TerrainCollider's entity (a hit's Point), the surface of the terrain cell under it, with its Layer and Name; nil over a hole or off the terrain. [All modes; Runtime|Test; pure/read]
	GetSurface: (collider: Entity?, point: vector?) -> SurfaceInfo?,
	-- Combine named project layers; omitted query masks include every layer. [All modes; Runtime|Test; pure/read]
	LayerMask: (...string) -> number,
	-- Unique overlapping collider entities sorted by UUID; default identity rotation. [All modes; Runtime|Test; pure/read]
	OverlapBox: (center: vector, halfExtents: vector, rotation: Quat?, layerMask: number?) -> {Entity},
	-- Unique overlapping collider entities sorted by UUID, of a capsule standing on base along the rotation's up axis (default identity), height its total height and radius its radius, as a CharacterController's. [All modes; Runtime|Test; pure/read]
	OverlapCapsule: (base: vector, height: number, radius: number, rotation: Quat?, layerMask: number?) -> {Entity},
	-- Unique overlapping collider entities sorted by UUID. [All modes; Runtime|Test; pure/read]
	OverlapSphere: (center: vector, radius: number, layerMask: number?) -> {Entity},
	-- Closest hit, including sensors; normalize direction and reject invalid finite ranges. [All modes; Runtime|Test; pure/read]
	Raycast: (origin: vector, direction: vector, maxDistance: number, layerMask: number?) -> RaycastHit?,
	-- All hits sorted by distance then collider UUID. [All modes; Runtime|Test; pure/read]
	RaycastAll: (origin: vector, direction: vector, maxDistance: number, layerMask: number?) -> {RaycastHit},
	-- The surface of the water that holds the world point position at time seconds of world time (default Time.GetTime()): the Rectangle whose volume holds it with the highest surface there, else the scene's Ocean; nil where no water does. Inside a Rectangle's volume the Ocean is masked, so a cave above its lake is dry. A position beyond the world (a coordinate past 1e9 m) is an error, as for every water method. [All modes; Runtime|Test; pure/read]
	SampleWater: (position: vector, time: number?) -> WaterSample?,
	-- Set finite gravity within physics bounds for the session. [All modes; Runtime|Test; mutates]
	SetGravity: (gravity: vector) -> (),
	-- Closest swept sphere hit; radius obeys collider size bounds. [All modes; Runtime|Test; pure/read]
	SphereCast: (origin: vector, radius: number, direction: vector, maxDistance: number, layerMask: number?) -> RaycastHit?,
}

-- Queries and gravity for the active scene's 2D physics world, in the XY plane.
declare Physics2D: {
	-- Current 2D world gravity (Z is 0). [All modes; Runtime|Test; pure/read]
	GetGravity: () -> vector,
	-- Unique overlapping 2D collider entities sorted by UUID; the box rotated by angle degrees about +Z (0 by default). [All modes; Runtime|Test; pure/read]
	OverlapBox: (center: vector, halfExtents: vector, angle: number?, layerMask: number?) -> {Entity},
	-- Unique overlapping 2D collider entities sorted by UUID; radius obeys collider size bounds. [All modes; Runtime|Test; pure/read]
	OverlapCircle: (center: vector, radius: number, layerMask: number?) -> {Entity},
	-- Closest 2D hit, including sensors; vectors in the plane (Z ignored, results with Z 0). [All modes; Runtime|Test; pure/read]
	Raycast: (origin: vector, direction: vector, maxDistance: number, layerMask: number?) -> RaycastHit?,
	-- All 2D hits sorted by distance then collider UUID. [All modes; Runtime|Test; pure/read]
	RaycastAll: (origin: vector, direction: vector, maxDistance: number, layerMask: number?) -> {RaycastHit},
	-- Set the 2D world's gravity from the vector's X and Y for the session. [All modes; Runtime|Test; mutates]
	SetGravity: (gravity: vector) -> (),
}

-- Deterministic shared simulation randomness. Invalid arguments never advance the stream.
declare Random: {
	-- True with probability in [0,1], default one half. [All modes; Runtime|Test; mutates]
	Bool: (probability: number?) -> boolean,
	-- Chooses from a nonempty dense one-based array; frozen arrays may be read. [All modes; Runtime|Test; mutates]
	Choice: <T>(array: {T}) -> T,
	-- Uniform integer in inclusive bounds, each within the exact-number integer range. [All modes; Runtime|Test; mutates]
	Integer: (min: number, max: number) -> number,
	-- Creates an independent local stream; allowed in read-only evaluation. Its state is a script value outside the state hash, and a constant seed repeats the same sequence in every session: seed it from Random.Integer (Random.New(Random.Integer(0, 2147483647))) to follow the session seed. Not available at a module's top level. [All modes; Runtime|Test; pure/read]
	New: (seed: number) -> RandomGenerator,
	-- Uniform in [min,max); defaults to [0,1), one argument is the maximum. Equal bounds still consume one draw. [All modes; Runtime|Test; mutates]
	Number: (min: number?, max: number?) -> number,
	-- Reseeds with a nonnegative exact integer no greater than 2^53-1. [All modes; Runtime|Test; mutates]
	Seed: (seed: number) -> (),
	-- Fisher-Yates shuffle in place, returning the same array. Rejects holes, dictionary keys and frozen tables. [All modes; Runtime|Test; mutates]
	Shuffle: <T>(array: {T}) -> {T},
	-- Uniform unit direction using two draws and deterministic trigonometry. [All modes; Runtime|Test; mutates]
	UnitVector: () -> vector,
}

-- A game's save data: options and progress kept across runs, in the play session's store.
declare SaveData: {
	-- Writes the store where the game keeps it: the Runtime's user://SaveData/Store.json (replaced atomically and flushed to the disk), editor play's Library/SaveData/Store.json (a read-only editor's private store). Returns true, or false and the reason (a headless Runtime reads its store and never writes it; a failed write). Test runs, replays, recordings and lockstep sessions keep their store in memory: Commit returns true and writes nothing. [All modes; Runtime|Test; mutates]
	Commit: () -> (boolean, string?),
	-- Deletes the value saved under key; returns whether there was one. [All modes; Runtime|Test; mutates]
	Delete: (key: string) -> boolean,
	-- Returns the value saved under key (1 to 256 bytes of UTF-8), or nil when there is none: a boolean, number, string, array or table of string keys, as it was set. [All modes; Runtime|Test; pure/read]
	Get: (key: string) -> any,
	-- Returns the keys of the saved values, sorted by their bytes. [All modes; Runtime|Test; pure/read]
	GetKeys: () -> {string},
	-- Returns why the store the session started with could not be read, or nil: the game started with no save data, and the file was moved aside as Store.corrupt-<n>.json, or left in place by a headless Runtime (the next windowed run moves it aside) or when it could not be moved. [All modes; Runtime|Test; pure/read]
	GetLoadError: () -> string?,
	-- Saves value under key; nil deletes it. A value is what converts to JSON: nil, booleans, finite numbers, strings, arrays and tables of string keys (no functions, cycles or mixed keys), nesting at most 64 arrays and tables. The store is part of the session's state hash and lasts across Scene.Load and Scene.Reload; it outlives the run only once SaveData.Commit writes it. The whole store is at most 1048576 bytes of compact JSON; a Set past it raises, naming the size. [All modes; Runtime|Test; mutates]
	Set: (key: string, value: any) -> (),
}

-- Active-scene operations; searches return canonical order and never expose pending destruction.
declare Scene: {
	-- Creates immediately with a seeded ID and default name Entity (a name is at most 256 bytes). Runs OnCreate before returning; use IsValid if it may destroy itself. Its OnStart runs at the next start flush, before its first update: the running one when called from an OnStart or an OnCreate it runs, the scene's startup flush when called from a startup OnCreate, otherwise the next fixed step's, before that tick's OnFixedUpdate; never in the frame phase, so OnUpdate and OnLateUpdate pass it by until then (while the time scale is 0, until the first tick after it returns), and a physics body it is given (3D or 2D) exists from that OnStart on, wherever it was created; before that OnStart (in the creating callback, for example) it need not exist yet: Physics.GetBodyBounds is nil and the body methods raise 'has no physics body' (RigidBody2D's 'has no 2D physics body'). [All modes; Runtime|Test; mutates]
	CreateEntity: (name: string?, parent: Entity?) -> Entity,
	-- Marks the entity and descendants immediately; the session performs lifecycle teardown and destruction at its safe point. [All modes; Runtime|Test; mutates]
	Destroy: (entity: Entity) -> (),
	-- Returns all matching names in canonical scene order. [All modes; Runtime|Test; pure/read]
	FindAllByName: (name: string) -> {Entity},
	-- Returns all tagged entities in canonical scene order. [All modes; Runtime|Test; pure/read]
	FindAllByTag: (tag: string) -> {Entity},
	-- Returns every entity carrying a script-visible component; unknown names raise a located error. [All modes; Runtime|Test; pure/read]
	FindAllWithComponent: (name: string) -> {Entity},
	-- Finds an exact 16-digit hexadecimal UUID; malformed IDs error, absent entities return nil. [All modes; Runtime|Test; pure/read]
	FindByID: (id: string) -> Entity?,
	-- Returns the first matching name in canonical scene order, or nil. [All modes; Runtime|Test; pure/read]
	FindByName: (name: string) -> Entity?,
	-- Resolves an escaped absolute hierarchy path; missing, malformed or ambiguous paths return nil. [All modes; Runtime|Test; pure/read]
	FindByPath: (path: string) -> Entity?,
	-- Returns the first tagged entity in canonical scene order, or nil. [All modes; Runtime|Test; pure/read]
	FindByTag: (tag: string) -> Entity?,
	-- Returns the scene asset the current scene came from, or nil for a scene without one. [All modes; Runtime|Test; pure/read]
	GetCurrent: () -> AssetRef?,
	-- Returns the number of live entities, excluding pending destruction. [All modes; Runtime|Test; pure/read]
	GetEntityCount: () -> number,
	-- Returns the fingerprints of up to 4096 entities under one FingerprintOptions, in order, as Entity:GetFingerprint gives each: one filter resolution and one call for a town's citizens and props. Raises as GetFingerprint does, naming the entity's index; the entities must be live (one pending destruction is refused). [All modes; Runtime|Test; pure/read]
	GetFingerprints: (entities: {Entity}, options: FingerprintOptions?) -> {string},
	-- Returns a detached copy of the parameters passed to the current scene. [All modes; Runtime|Test; pure/read]
	GetLoadParameters: () -> {[string]: any},
	-- Returns the scene name. [All modes; Runtime|Test; pure/read]
	GetName: () -> string,
	-- Returns the first active Primary camera in canonical order without a CameraTarget (a target camera never renders the game view), or nil. [All modes; Runtime|Test; pure/read]
	GetPrimaryCamera: () -> Entity?,
	-- Instantiates through the shared prefab path and invokes OnCreate for the complete subtree before returning. A position that cannot be represented under the parent raises a located error before anything is created. Its OnStart callbacks and physics bodies follow Scene.CreateEntity's rule: the bodies exist from OnStart on. [All modes; Runtime|Test; mutates]
	Instantiate: (prefab: AssetRef, position: vector?, rotation: Quat?, parent: Entity?) -> Entity,
	-- Requests a scene/VM replacement with copied JSON parameters; never destroys the calling VM inline. Requested in a fixed step (OnFixedUpdate, an OnStart there, a physics, animation or UI callback, a task, a test case), it applies after that tick: the frame runs no further fixed step and replaces the scene at its end, whatever the frame rate; requested by a scene's startup OnCreate or OnStart, after the next tick; requested in OnUpdate or OnLateUpdate, at that frame's end. Until then another Scene.Load or Scene.Reload raises InvalidState: keep a flag once a transition is requested (two behaviours may request in one tick) and request nothing more. [All modes; Runtime|Test; mutates]
	Load: (scene: AssetRef, parameters: {[string]: any}?) -> (),
	-- Requests a restart of the current scene from the document it started from; parameters replace the load parameters, absent keeps them. It applies when Scene.Load's request would: after the requesting tick for a fixed step's request, after the next tick for a startup callback's, at that frame's end for OnUpdate's or OnLateUpdate's. Until then another Scene.Load or Scene.Reload raises InvalidState: keep a flag once a transition is requested and request nothing more. [All modes; Runtime|Test; mutates]
	Reload: (parameters: {[string]: any}?) -> (),
}

-- Behaviour class registration.
declare Script: {
	-- Authenticate a behaviour class and return the exact same table. The class may set RunsWhileWorldPaused = true (a boolean, read by Script.Define, so set it on the class before the call): its OnFixedUpdate, OnUpdate, OnLateUpdate and tasks then run while the world is paused (Time.PauseWorld), as a pause menu's must, and its tasks count the session's ticks; every other behaviour holds then. [All modes; LoadTime|Runtime|Test; pure/read]
	Define: <T>(name: string, class: T) -> T,
}

-- Caller-owned coroutines scheduled in simulation ticks. All scheduling and waits require writable execution.
declare Task: {
	-- Cancels without resuming; cancelling a completed or already cancelled task succeeds. [All modes; Runtime|Test; mutates]
	Cancel: (handle: TaskHandle) -> (),
	-- Schedules the caller-owned function after ceil(seconds/fixedDelta) ticks, at least one. [All modes; Runtime|Test; mutates]
	Delay: (seconds: number, fn: () -> ()) -> TaskHandle,
	-- Runs immediately to the first yield/end; inherits the caller's entity, case and deadline. [All modes; Runtime|Test; mutates]
	Spawn: (fn: () -> ()) -> TaskHandle,
	-- Yields a task or case for ceil(seconds/fixedDelta) ticks, at least one; invalid in nonyieldable callbacks. [All modes; Runtime|Test; mutates]
	Wait: (seconds: number) -> (),
	-- Yields for an exactly representable nonnegative integer number of ticks, at least one. [All modes; Runtime|Test; mutates]
	WaitTicks: (ticks: number) -> (),
}

-- Feature test suites, assertions, waits and deterministic input. A reported message shows authored locations and keeps at most 8192 bytes, truncated and marked like a log entry. A failed Test.ExpectEqual or Test.ExpectNear adds its values after the message, which is cut first so they always fit: nil, booleans and numbers (shortest round-trip form) as Luau writes them, strings quoted (their first 128 bytes, then their length), vectors, Colors and Quats by component, Entities and AssetRefs by UUID and other values by type name. A case's report keeps at most 32 failures for expectations and unexpected script errors, the last then counting any further ones as [truncated: <n> more failures], and a suite at most 1024 such failures. Test.Inject* queues at most 1024 events per input tick.
declare Test: {
	-- Capture exactly the requested current-and-following ticks; yield until grouped audio is ready. [All modes; Test; mutates]
	CaptureAudio: (ticks: number) -> TestAudioLevels,
	-- Register a case while collecting the suite body; the name is nonempty, unique in the suite and at most 256 bytes, and a suite has at most 4096 cases. [All modes; Test; pure/read]
	Case: (name: string, fn: () -> (), options: TestCaseOptions?) -> (),
	-- Record a failed condition and continue the case. [All modes; Test; pure/read]
	Expect: (condition: boolean, message: string?) -> (),
	-- Record a failed Luau equality comparison of actual with expected. The failure shows the message (default "expected values to be equal") followed by (got <actual>, expected <expected>). [All modes; Test; pure/read]
	ExpectEqual: (actual: any, expected: any, message: string?) -> (),
	-- Compare finite numbers or vector components with an absolute epsilon, default 0.00001. The failure shows the message (default "values differ by more than epsilon") followed by (got <actual>, expected <expected>, epsilon <epsilon>). [All modes; Test; pure/read]
	ExpectNear: (actual: number | vector, expected: number | vector, epsilon: number?, message: string?) -> (),
	-- Claim one nonfatal error occurrence in the current case using a Luau message pattern of at most 1024 bytes; the case keeps at most 256 unclaimed errors to claim. [All modes; Test; pure/read]
	ExpectScriptError: (pattern: string, withinTicks: number) -> (),
	-- End this case as failed. A case thread, or a task a behaviour spawned (which is cancelled), never runs past the call, even inside pcall; a lifecycle callback cannot yield, so there the call raises a script error that unwinds to the nearest pcall. The outcome stays latched either way. [All modes; Test; pure/read]
	Fail: (message: string) -> (),
	-- Returns the XXH64 of an audio clip's samples decoded to 32-bit float at its own rate, as 16 hexadecimal digits; test suites only. [All modes; Test; pure/read]
	GetAudioClipDigest: (clip: AssetRef) -> string,
	-- Returns the voice of entity's AudioSource now, or nil without one (not playing, a once-played clip that ended, no AudioSource): Voice, the engine's voice handle as 16 hexadecimal digits; CursorFrames and LengthFrames, its position and length in its clip's frames; StartFrame, the frame it started at (AudioSourceEffects' StartOffset or RandomStartOffset, or AudioSource:Play's offset); LowPass and HighPass, its filter's cutoffs in Hz (0 off); Send, its reverb send; Pitch, its pitch times its group's; Gain and the Occlusion fields, what sound through walls makes of it (TestAudioSource). Deterministic, since a test run owns audio time; gameplay never reads a playback position. Test suites only. [All modes; Test; pure/read]
	GetAudioSource: (entity: Entity) -> TestAudioSource?,
	-- Returns the hash of a DecalSet entity's placements (the XXH64 of each held placement's position, rotation, size, opacity, time and serial, oldest first) as 16 hexadecimal digits, or nil before its first placement or without a DecalSet; the same in every configuration, so a suite compares it across runs; test suites only. [All modes; Test; pure/read]
	GetDecalSetDigest: (entity: Entity) -> string?,
	-- Read an entity's position in the last render snapshot. [All modes; Test; pure/read]
	GetExtractedPosition: (entity: Entity) -> vector?,
	-- Read the last completed render extraction. [All modes; Test; pure/read]
	GetLastExtraction: () -> TestExtraction,
	-- Returns the session's music voice as of the last AudioUpdate phase (Audio.PlayMusic), or nil without one (no music, or a clip played once that ended): Voice, the engine's voice handle as 16 hexadecimal digits, the same while the voice is kept, so a suite tells a track that plays on through Scene.Load from a restart; Clip; Intro, the intro the voice started with (nil for none), and InIntro, whether it still plays it; CursorFrames and LengthFrames, in the frames of the clip it plays (the intro's while InIntro); FadeVolume, the voice's level, a multiplier of its Volume; and FadingOut, the music voices still fading out. Deterministic, since a test run owns audio time; test suites only. Raises "audio is unavailable" outside a play session. [All modes; Test; pure/read]
	GetMusic: () -> TestMusic?,
	-- Returns the seeded particle hash of a ParticleEmitter entity (the XXH64 of its live particles, random stream and emission state) as 16 hexadecimal digits, or nil before its first Particles phase or without a ParticleEmitter; the same in every configuration, so a suite compares it across runs; test suites only. [All modes; Test; pure/read]
	GetParticleDigest: (entity: Entity) -> string?,
	-- Returns the digest of an Animator entity's pose sampled in the last fixed step (the XXH64 of its joint model matrices and morph weights) as 16 hexadecimal digits, or nil without a pose; the same in every configuration, so a suite compares it across runs; test suites only. [All modes; Test; pure/read]
	GetPoseDigest: (entity: Entity) -> string?,
	-- Read where an entity's rendered origin (its mesh, static mesh or text) lies on screen in the last render snapshot: x and y in scene pixels from the top-left corner and z its distance along the view, projected in render space with the vertex shader's float operations, so a suite measures how steadily an object draws far from the origin; nil when it is not drawn or lies nearer than the camera's near plane. [All modes; Test; pure/read]
	GetProjectedPosition: (entity: Entity) -> vector?,
	-- Returns the listener's reverb as the last AudioUpdate phase blended it from the scene's AudioReverbZones at the listener's heard pose (RoomSize, Damping, Width and Wet, each 0 to 1; Wet 0 outside every zone), or nil in a session without audio. Test suites only. [All modes; Test; pure/read]
	GetReverb: () -> TestReverb?,
	-- Read the current scene's VM's error occurrences newer than an exclusive error cursor; claimed errors remain visible. The VM keeps the 256 distinct errors with the latest occurrences. A scene transition (Scene.Load, Scene.Reload) replaces the VM, so the next scene's list starts empty: an error the previous scene raised, in the transition's frame too, is read only by a case that ran in that scene (the case that requested the transition reads those raised before it returned), and the suite's scriptErrors count in the run's report counts it. [All modes; Test; pure/read]
	GetScriptErrors: (since: number?) -> {ScriptError},
	-- Read the canonical simulated state hash: the world (every entity with its serialized components, the tick, the session's Random state, the id draws and every body's physics state), never script tables, audio or input. It includes the tick, so two reads at different ticks always differ: compare two runs with input.replay's stateHash instead. [All modes; Test; pure/read]
	GetStateHash: () -> string,
	-- Returns the hash of a Trail entity's recorded points (the XXH64 of each point's position and tick, oldest first) as 16 hexadecimal digits, or nil before its first Particles phase or without a Trail; the same in every configuration, so a suite compares it across runs; test suites only. [All modes; Test; pure/read]
	GetTrailDigest: (entity: Entity) -> string?,
	-- Queue a named button state or analog value (with a nil or Down state) for the next unapplied input tick. A button stays down until an Up (Tap releases it on the next tick), and an analog value holds on every later tick until another value is injected for the action (0 releases it). [All modes; Test; mutates]
	InjectAction: (name: string, state: InputEventState?, value: number?) -> (),
	-- Queue a gamepad button state, or an engine-convention axis value when the third argument is a number. [All modes; Test; mutates]
	InjectGamepad: ((index: number, button: GamepadButton, state: InputEventState) -> ()) & ((index: number, axis: GamepadAxis, value: number) -> ()),
	-- Queue a key state for the next unapplied input tick. [All modes; Test; mutates]
	InjectKey: (key: Key, state: InputEventState) -> (),
	-- Queue a mouse button and optional finite XY position. [All modes; Test; mutates]
	InjectMouse: (button: MouseButton, state: InputEventState, position: vector?) -> (),
	-- Queue a mouse move to a finite XY position in view coordinates for the next unapplied input tick. [All modes; Test; mutates]
	InjectMouseMove: (position: vector) -> (),
	-- Queue a scroll of a finite XY delta (wheel steps, y up-positive) for the next unapplied input tick. [All modes; Test; mutates]
	InjectScroll: (delta: vector) -> (),
	-- Queue the frame-time signal name (1 to 64 bytes of UTF-8) for the next unapplied input tick, where Input.WasSignalled reads it: how a test takes the decisions a live session posts with Input.PostSignal, which test runs ignore. [All modes; Test; mutates]
	InjectSignal: (name: string) -> (),
	-- Queue committed text (non-empty UTF-8) for the next unapplied input tick, as typed characters. [All modes; Test; mutates]
	InjectText: (text: string) -> (),
	-- Synchronously reload a script in an editor test. [EditorOnly; Test; mutates]
	ReloadScript: (asset: AssetRef) -> (),
	-- Capture a screenshot through the owning host; a suite takes at most 256 screenshots, and a later call raises an error without capturing. [All modes; Test; mutates]
	Screenshot: (name: string) -> (),
	-- Replaces the session's save data with values (keys of 1 to 256 bytes, values SaveData.Set takes), as a game finds it at its start: how a suite seeds the store a test run keeps in memory, empty until it does. Each case of an Isolation "Case" suite starts empty again; a case that seeds the store and calls Scene.Reload() returns in that tick, and a later case of an Isolation "Suite" suite sees the reloaded scene read it. [All modes; Test; mutates]
	SetSaveData: (values: {[string]: any}) -> (),
	-- End this case as skipped without erasing earlier failures; it stops its caller the way Test.Fail does, and the outcome stays latched. [All modes; Test; pure/read]
	Skip: (reason: string) -> (),
	-- Construct a suite without executing its body; the name is UTF-8 without NUL and at most 256 bytes. [All modes; LoadTime|Runtime|Test; pure/read]
	Suite: (name: string, body: () -> (), options: TestSuiteOptions?) -> TestSuite,
	-- Yield a test thread for simulation ticks. [All modes; Test; pure/read]
	WaitTicks: (ticks: number) -> (),
	-- Evaluate the predicate now and after every following tick until it returns true; it must return a boolean (anything else is a script error). Still false after timeoutTicks ticks, the case fails with "Test.WaitUntil exceeded its tick limit" at this call. [All modes; Test; pure/read]
	WaitUntil: (predicate: () -> boolean, timeoutTicks: number) -> (),
}

-- Phase-aware simulation time; use fixed time for deterministic gameplay.
declare Time: {
	-- Returns the fixed step in the fixed phase (the time scale changes how many steps a frame runs, not their length) and the scaled frame delta in seconds in the frame phase. [All modes; Runtime|Test; pure/read]
	GetDeltaTime: () -> number,
	-- Returns the session's fixed step in seconds. [All modes; Runtime|Test; pure/read]
	GetFixedDeltaTime: () -> number,
	-- Returns the current rendered-frame index. It counts rendered frames, not ticks, so it depends on the frame rate (one a tick in lockstep, any number in live play): for presentation and tests, never for gameplay or hashed state. [All modes; Runtime|Test; pure/read]
	GetFrameCount: () -> number,
	-- Returns one during the fixed phase, otherwise this frame's interpolation alpha. [All modes; Runtime|Test; pure/read]
	GetInterpolationAlpha: () -> number,
	-- Returns monotonic wall-clock seconds from an unspecified epoch. Nondeterministic; never use for gameplay. [All modes; Runtime|Test; pure/read]
	GetRealTime: () -> number,
	-- Returns the session's current tick, which counts every fixed step, paused world or not: the clock of the behaviours that run while the world is paused. [All modes; Runtime|Test; pure/read]
	GetSessionTick: () -> number,
	-- Returns the session's simulation seconds: its tick multiplied by the fixed delta, which counts on while the world is paused (Time.GetTime, the world's, holds). [All modes; Runtime|Test; pure/read]
	GetSessionTime: () -> number,
	-- Returns the world's current simulation tick, which holds while the world is paused (Time.PauseWorld); it equals Time.GetSessionTick in a session that never paused. [All modes; Runtime|Test; pure/read]
	GetTick: () -> number,
	-- Returns the world's simulation seconds: its tick multiplied by the fixed delta. It holds while the world is paused (Time.PauseWorld). [All modes; Runtime|Test; pure/read]
	GetTime: () -> number,
	-- Returns the current session time scale. [All modes; Runtime|Test; pure/read]
	GetTimeScale: () -> number,
	-- Returns whether the world is paused for the next fixed step: the latest Time.PauseWorld or Time.ResumeWorld, which takes effect then. [All modes; Runtime|Test; pure/read]
	IsWorldPaused: () -> boolean,
	-- Pauses the world from the next fixed step on: physics and 2D physics, sprite and skeletal animation, the crowd's NavAgents, particles and the native module's systems hold, and only behaviours whose class sets RunsWhileWorldPaused run OnFixedUpdate, OnUpdate, OnLateUpdate and tasks, while input, the UI, its OnUi callbacks, the start and destroy flushes and the transform updates run on. The world's clock (Time.GetTick, Time.GetTime) holds. sounds: Pause (the default) holds the world's voices, those of every group but Music and Ui (the Sfx and Ambience groups'), Finish lets them play on; the Music and Ui groups play on either way, so music and stingers sound under a pause menu. Not the host's session pause (play.pause), which stops every tick. It is session state, like the time scale: it lasts across Scene.Load and Scene.Reload, so call Time.ResumeWorld before loading or restarting a scene (a level's restart), or the new scene starts with its world paused. Refused during read-only evaluation. [All modes; Runtime|Test; mutates]
	PauseWorld: (sounds: WorldPauseSounds?) -> (),
	-- Resumes the world from the next fixed step on, its bodies with the velocities they had, its held voices playing again. Refused during read-only evaluation. [All modes; Runtime|Test; mutates]
	ResumeWorld: () -> (),
	-- Sets the session time scale in [0, 100]; refused during read-only evaluation. At 0 frames run without a fixed step, so an entity created meanwhile (in OnUpdate, OnLateUpdate or by an evaluation) gets no OnStart or OnUpdate until the first tick after the scale returns: spawn what must run while paused before setting the scale to 0. To pause a game while its menus run, pause its world instead (Time.PauseWorld), which keeps the ticks and the UI going. [All modes; Runtime|Test; mutates]
	SetTimeScale: (scale: number) -> (),
}

-- The game UI's interaction state in the running scene: keyboard and gamepad focus, the widget under the pointer and the one it presses, and where elements were laid out. UI events reach behaviours through the OnUi callbacks, which bubble from the element to its ancestors.
declare Ui: {
	-- Returns the UI element that has keyboard and gamepad focus, or nil. [All modes; Runtime|Test; pure/read]
	GetFocus: () -> Entity?,
	-- Returns the interactable UI widget under the pointer, or nil. [All modes; Runtime|Test; pure/read]
	GetHovered: () -> Entity?,
	-- Returns the UI widget the held pointer pressed, or nil. [All modes; Runtime|Test; pure/read]
	GetPressed: () -> Entity?,
	-- Returns element's rectangle in the current UI layout, in scene pixels (which are view coordinates unless the output is upscaled) or, for an element of a World canvas, in that canvas's own pixels, with its canvas; nil when it is not laid out. Min and Max are the rectangle before its UiRotation turn (an element's own or an ancestor's); ui.tree reports the turned corners. [All modes; Runtime|Test; pure/read]
	GetRect: (element: Entity) -> UiElementRect?,
	-- Returns whether the pointer was over a UI image, text or widget that catches it at this tick, so gameplay can ignore clicks meant for the UI. [All modes; Runtime|Test; pure/read]
	IsPointerOverUi: () -> boolean,
	-- Moves focus to element, a laid-out, interactable and focusable UI widget, or clears it with nil; OnUiFocus follows in the next UiEvents phase. Any other element raises a located error saying why. [All modes; Runtime|Test; mutates]
	SetFocus: (element: Entity?) -> (),
}
