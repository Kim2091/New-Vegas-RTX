// Fallout: New Vegas addresses. The only place in this repository where they are written down: code uses the names.
// Source: the decompilation at https://github.com/momusdigital/fnv_decomp (CC0), checked against the exe's code.
#pragma once
#include <cstdint>

namespace fnv::addr
{
	struct Address
	{
		const char* name;
		uintptr_t address;
		const char* version;
		const char* what;
	};

	// FalloutNV.exe 1.4.0.525 (Steam and GOG, with or without the 4 GB patch).
	constexpr Address kSetupCamera { "NiDX9Renderer::SetupCamera", 0x00E6C780, "1.4.0.525",
		"Builds the view and projection for a camera and hands them to Direct3D. Stores the camera position in "
		"kCameraPosition and gives Direct3D a view that only rotates." };
	constexpr Address kSetupCameraEnd { "end of NiDX9Renderer::SetupCamera", 0x00E6CF40, "1.4.0.525",
		"First address after the routine (the next function starts here)." };
	constexpr Address kSetViewReturn { "return from SetTransform(D3DTS_VIEW) in SetupCamera", 0x00E6C99C, "1.4.0.525",
		"Return address of the device call that sets the camera's view matrix." };
	constexpr Address kCameraPosition { "camera position (NiPoint3)", 0x011F474C, "1.4.0.525",
		"World position of the camera being drawn. The engine subtracts it from every world and bone matrix, so "
		"what reaches Direct3D is relative to the camera." };

	// The exe's link time stamp (PE header), the same for GOG, Steam and the patched Epic exe
	// (New Vegas RTX 1.4.0's exe table) and kept by the 4 GB patch. Unlike code
	// bytes, no mod changes it at run time, so it identifies the exe even when other mods have hooked the routines.
	constexpr uint32_t kExeTimeStamp = 0x4E0D50ED;

	// The first bytes of SetupCamera, to tell this exe from another version before anything is read or changed.
	constexpr unsigned char kSetupCameraCode[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC, 0x74, 0x53, 0x56, 0x8B, 0xF1 };
	// The view call itself: mov edx,[eax]; mov eax,[edx+0xB0] (IDirect3DDevice9::SetTransform); call eax.
	constexpr uintptr_t kSetViewCall = 0x00E6C992;
	constexpr unsigned char kSetViewCallCode[] = { 0x8B, 0x10, 0x8B, 0x82, 0xB0, 0x00, 0x00, 0x00, 0xFF, 0xD0 };

	// Game settings (Fallout.ini, FalloutPrefs.ini). Taken from New Vegas RTX 1.4.0 (src/shared/fnv_exe.hpp) and
	// checked against the exe: the vtables below each start with code pointers into .text.
	constexpr Address kIniSettings { "INISettingCollection* (Fallout.ini)", 0x011F96A0, "1.4.0.525",
		"Pointer to the collection holding the Fallout.ini settings. Its list of settings starts at +0x10C." };
	constexpr Address kRendererSettings { "RendererSettingCollection* (FalloutPrefs.ini)", 0x011F35A4, "1.4.0.525",
		"Pointer to the collection holding the FalloutPrefs.ini settings." };
	// Both collections: the full path of their file, char[260] (IniFile in src/staging/blk_00c40000_od.cpp of the decompilation:
	// WriteSetting, 0x00C43E90, passes it to WritePrivateProfileString).
	constexpr uintptr_t kSettingsFile = 0x04;
	constexpr Address kIniSettingsVtable { "INISettingCollection vtable", 0x0101772C, "1.4.0.525", "" };
	constexpr Address kRendererSettingsVtable { "RendererSettingCollection vtable", 0x01018508, "1.4.0.525", "" };
	constexpr Address kIniSettingVtable { "SettingT<INISettingCollection> vtable", 0x01017720, "1.4.0.525", "" };
	constexpr Address kRendererSettingVtable { "SettingT<RendererSettingCollection> vtable", 0x010184FC, "1.4.0.525", "" };
	constexpr Address kLodLandDrop { "copy of fLODLandDropAmount for the land LOD shader constants", 0x011AD808, "1.4.0.525",
		"src/fallout/misc/main.cpp (taken while the scene graph is built), read by ShadowLightShader LODLandParams, pass 254" };
	// The second, low detail pass over the loaded ground (pass 560, BSSM_LANDLO_A): the distant land textures drawn
	// over the same mesh, fading in with the distance. TES::LeaveInterior sets the switch when the player arrives
	// outdoors in a world with distant land; BSShaderPPLightingProperty::AddLandscapePasses_2x (0x00BDF3E0) is its
	// only reader. In worlds without distant land the switch is 0 and the engine leaves the pass out.
	constexpr Address kLandFadeSet { "mov byte [0x011F94AB], 1 in TES::LeaveInterior", 0x00454A98, "1.4.0.525",
		"src/fallout_shared/tes.cpp in the decompilation. The last byte is the value written." };
	constexpr unsigned char kLandFadeSetCode[] = { 0xC6, 0x05, 0xAB, 0x94, 0x1F, 0x01, 0x01 };
	// The engine draws distant water with passes of its own (575 BSSM_WATER_LOD, 576 without reflections), whose shader
	// WATER034 reads no texture. WaterShaderProperty picks them by the byte at +0x61, "distant water", which
	// TESWaterSystem::AddLODWater sets. With both jumps to that choice out of the way it picks a near water pass by the
	// property's other bytes. Read from the exe; the routine (around 0x00B6A0A4) is not in the decompilation yet.
	constexpr Address kFarWaterColoured { "distant water pass, meshes with vertex colours", 0x00B6A1B4, "1.4.0.525",
		"cmp byte [esi+0x61],0; jne 0x00B6A379." };
	constexpr unsigned char kFarWaterColouredCode[] = { 0x80, 0x7E, 0x61, 0x00, 0x0F, 0x85, 0xBB, 0x01, 0x00, 0x00 };
	constexpr unsigned char kFarWaterColouredNear[] = { 0x80, 0x7E, 0x61, 0x00, 0x66, 0x0F, 0x1F, 0x44, 0x00, 0x00 };
	constexpr Address kFarWaterPlain { "distant water pass, meshes without vertex colours", 0x00B6A373, "1.4.0.525",
		"cmp byte [esi+0x61],0; je 0x00B6A38E, which becomes a jump that is always taken." };
	constexpr unsigned char kFarWaterPlainCode[] = { 0x80, 0x7E, 0x61, 0x00, 0x74, 0x15 };
	constexpr unsigned char kFarWaterPlainNear[] = { 0x80, 0x7E, 0x61, 0x00, 0xEB, 0x15 };
	// A water object refracts (byte +0x81) when its placeable water form carries the flag 0x200 and the setting
	// bUseWaterRefractions is on. The form of the distant water has no such flag, and a mod's water can lack it too.
	constexpr Address kWaterRefractionFlag { "refraction flag of the water form in TESWaterSystem::UpdateWaterShaderProperties",
		0x004E3A70, "1.4.0.525", "src/fallout_shared/teswater.cpp (0x004E3590) in the decompilation: movzx eax,al; "
		"test eax,eax; je 0x004E3A94. Without the jump the setting alone decides." };
	constexpr unsigned char kWaterRefractionFlagCode[] = { 0x0F, 0xB6, 0xC0, 0x85, 0xC0, 0x74, 0x1D };
	constexpr unsigned char kWaterRefractionFlagUnread[] = { 0x0F, 0xB6, 0xC0, 0x85, 0xC0, 0x90, 0x90 };
	// The ripple map of a water form is drawn once per frame and handed to the water objects of that form (property
	// +0x138) by one routine, which TESWaterSystem calls for each group in its list of loaded water. The distant water is
	// a group of its own outside that list, so it never gets a ripple map and the shader takes the flat default one. The
	// call below clears the table of the forms already drawn this frame, just before the list is walked.
	constexpr Address kRippleFormsClearCall { "call that clears the ripple maps' table of forms", 0x004E308F, "1.4.0.525",
		"In the TESWaterSystem routine at 0x004E21B0: call 0x00438AF0 with ecx = TESWaterSystem + 0x6C. It runs when any "
		"water is in view, also when only distant water is." };
	constexpr unsigned char kRippleFormsClearCallCode[] = { 0xE8, 0x5C, 0x5A, 0xF5, 0xFF };
	constexpr Address kRippleFormsClear { "clears a table (NiTMap::RemoveAll)", 0x00438AF0, "1.4.0.525", "thiscall(this)." };
	constexpr Address kRippleMapUpdate { "draws and hands out a water group's ripple map", 0x004E3D60, "1.4.0.525",
		"thiscall(TESWaterSystem* this, group*), src/staging/blk_004e0000_od.cpp in the decompilation." };
	// TESWaterSystem: the distant water's group and the table of forms. A group: the byte that says it is in view.
	constexpr uintptr_t kWaterSystemFarGroup = 0x48, kWaterSystemRippleForms = 0x6C, kWaterGroupInView = 0x5D;
	// Every frame Sun::StartSunOcclusion asks for a test of how much of the sun can be seen, by the byte it sets in the
	// Sun; Sun::Update sizes the sun's glare by the answer and nothing else reads it. The last byte is the value written.
	constexpr Address kSunCheckWanted { "mov eax,[ebp-8]; mov byte [eax+0x24], 1 in Sun::StartSunOcclusion", 0x00642869, "1.4.0.525",
		"src/staging/blk_00640000_od.cpp (0x00642860) in the decompilation; read by the routine at 0x006426A0, which "
		"draws the test with an occlusion query." };
	constexpr unsigned char kSunCheckWantedCode[] = { 0x8B, 0x45, 0xF8, 0xC6, 0x40, 0x24, 0x01 };
	constexpr unsigned char kSunCheckNotWanted[] = { 0x8B, 0x45, 0xF8, 0xC6, 0x40, 0x24, 0x00 };
	// The answer, called by Sun::Update only: 0 when nothing hides the sun, which is also what it gives without a test, 1
	// when all of it is hidden. The new code is fld1; ret.
	constexpr Address kSunHiddenShare { "Sun::GetSunOcclusionPercent", 0x006427C0, "1.4.0.525",
		"thiscall(Sun* this) -> float, src/staging/blk_00640000_od.cpp in the decompilation; its two callers are in "
		"Sun::Update (0x00641830)." };
	constexpr unsigned char kSunHiddenShareCode[] = { 0x55, 0x8B, 0xEC };
	constexpr unsigned char kSunAllHidden[] = { 0xD9, 0xE8, 0xC3 };
	constexpr Address kSettingsWrite { "SettingCollection INI write", 0x005E01B0, "1.4.0.525",
		"thiscall(this, const char* path): writes a whole collection to its INI file (at a quit, after the settings "
		"menu, on the console's SaveIniFiles)." };
	// push ebp; mov ebp,esp; sub esp,8: the six bytes the detour moves into its trampoline.
	constexpr unsigned char kSettingsWriteCode[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08 };
	// One line of the in-game console, as MenuConsole::Idle (0x0071B210) runs it: a Script on the stack takes the text,
	// compiles it as a console line with the picked reference as its owner, and runs it. src/fallout/interface/
	// menuconsole.cpp and src/fallout_shared/tesscript.cpp in the decompilation.
	constexpr Address kScriptInit { "Script::Script", 0x005AA0F0, "1.4.0.525", "thiscall(this). A Script is 0x54 bytes." };
	constexpr Address kScriptUntracked { "TESForm::NotifySaveLoadGameOfFormChange", 0x00484490, "1.4.0.525",
		"thiscall(this). The console calls it on each Script it makes." };
	constexpr Address kScriptSetText { "Script::SetText", 0x005ABE50, "1.4.0.525", "thiscall(this, const char*). Copies the text." };
	constexpr Address kScriptRunLine { "Script::CompileAndRun", 0x005AC400, "1.4.0.525",
		"thiscall(this, ScriptCompiler*, int kind, TESObjectREFR* owner). Kind 1 is a console line." };
	constexpr Address kScriptDone { "Script::~Script", 0x005AA1A0, "1.4.0.525", "thiscall(this)." };
	constexpr Address kConsole { "MenuConsole::Instance", 0x0071B160, "1.4.0.525",
		"cdecl(bool create). The first member of the console is its ScriptCompiler*." };
	constexpr Address kFonts { "FontManager::pInstance", 0x011F33F8, "1.4.0.525",
		"FontManager*, null until the game has loaded its fonts. MenuConsole's constructor measures its font and crashes before that." };
	// The lines the console shows (MenuConsole::PrintLine, 0x0071D0A0): a list of BSStringT<char> in the console. Each entry
	// holds the next entry, the one before and the text.
	constexpr uintptr_t kConsoleLines = 0x4, kConsoleLastLine = 0x8, kConsoleLineText = 0x8;
	constexpr Address kInterface { "InterfaceManager::GetSingleton", 0x004B7210, "1.4.0.525", "cdecl()." };
	// The interface's tips (InterfaceManager::TutorialManager, src/fallout/interface/interfacemanager.cpp): one uint32_t per
	// tip, whose bit 1 says that the player has seen it. A seen tip is not shown again.
	constexpr uintptr_t kInterfaceTips = 0x4D4;
	constexpr unsigned kTipCount = 41, kTipSeen = 2;
	constexpr Address kNoIdleCamera { "bDisableAutoVanityMode", 0x011E09E0, "1.4.0.525",
		"Setting. While its value is not 0, the camera does not start to circle around an idle player." };
	constexpr Address kPickedReference { "reference picked in the console", 0x007031C0, "1.4.0.525",
		"thiscall(InterfaceManager*) -> TESObjectREFR*, what `prid` or a click sets." };
	// The calls above as the console makes them, to tell which of them a mod has redirected. Each is E8 and a relative address.
	constexpr uintptr_t kConsoleLineCalls[][2] = { { 0x0071C802, 0x005AA0F0 }, { 0x0071C811, 0x00484490 },
		{ 0x0071C823, 0x005ABE50 }, { 0x0071C828, 0x004B7210 }, { 0x0071C82F, 0x007031C0 }, { 0x0071C846, 0x005AC400 },
		{ 0x0071C855, 0x005AA1A0 } };
	// One byte per menu class, not 0 while the menu is shown (src/bsmenu/menu.cpp).
	constexpr Address kMenuShown { "menu visibility", 0x011F308F, "1.4.0.525", "Indexed by the menu class, 1001 to 1084." };
	constexpr unsigned kFirstMenu = 1001, kLastMenu = 1084, kHudMenu = 1004, kLoadingMenu = 1007;
	// What the console's switches flip (src/fallout_shared/tesscriptfunctions.cpp, tesform.cpp and bstimer.cpp in the decompilation, read
	// back from the exe's code). `tm` hides the root of ALL menus, so the Pip-Boy, terminals and message boxes go with the display.
	constexpr Address kMenusOn { "menus visible (tm)", 0x0118C6F0, "1.4.0.525", "bool, 1 at the start" };
	constexpr Address kGodMode { "god mode (tgm)", 0x011E07BA, "1.4.0.525", "bool" };
	constexpr Address kThinking { "AI processing (tai)", 0x011F1220, "1.4.0.525", "bool, 1 at the start" };
	constexpr Address kNoCollision { "collision is off (tcl)", 0x011C3C0D, "1.4.0.525", "bool" };
	constexpr Address kGameSpeed { "global time multiplier (sgtm)", 0x011AC3A0, "1.4.0.525", "float" };
	// What `tfc 1` stops the world with, without its free camera: people, effects, particles, animations and leaves stand still, while the
	// player's view and the drawing go on (src/fallout/misc/main.cpp in the decompilation). The byte is at +7 of the object.
	constexpr Address kEngine { "OSGlobals*", 0x011DEA0C, "1.4.0.525", "" };
	constexpr uintptr_t kWorldFrozen = 0x07;
	// Not 0 once the game is asked to quit (0x005B6CB0 sets it). WinMain deletes the object on the way out and clears the pointer (0x0086B90E).
	constexpr uintptr_t kQuitRequested = 0x01;
	// The display of health, compass and ammunition is a menu of its own. Menu: its root tile at +0x04. Tile: its node at +0x2C.
	constexpr Address kDisplay { "HUDMainMenu*", 0x011D96C0, "1.4.0.525", "" };
	constexpr uintptr_t kMenuTile = 0x04, kTileNode = 0x2C;
	// Main::Swap draws the picture behind the menus again when this byte is not 0, and clears it (src/fallout/misc/main.cpp).
	// A menu sets it once when it opens. Mods that show the live game behind menus keep it set.
	constexpr Address kMenuBackgroundWanted { "menu background wanted", 0x011D890A, "1.4.0.525", "bool" };
	// The Pip-Boy (New Vegas RTX 1.4.0, src/comp/game/menu_bg.cpp): its state goes from closed over open requested, opening, open,
	// close requested and closing back to closed.
	constexpr Address kInterfaceManager { "InterfaceManager*", 0x011D8A80, "1.4.0.525", "" };
	constexpr uintptr_t kPipBoyState = 0x4BC;
	constexpr uint32_t kPipBoyClosed = 0;
	// Main::Swap shows the picture behind the menus only while this is true, and draws the world otherwise.
	constexpr Address kIsInMenuMode { "Interface::IsInMenuMode", 0x00702360, "1.4.0.525", "bool __cdecl(), only reads" };
	constexpr Address kInterfaceLock { "the interface's lock", 0x011F3330, "1.4.0.525",
		"CRITICAL_SECTION. Held while the picture behind the menus is drawn (0x00871DC0), and needed by the interface's update." };
	constexpr Address kPipBoyScreenCall { "call of the Pip-Boy screen's drawing", 0x008719F8, "1.4.0.525",
		"E8 and a relative address, to 0x00871A50, which waits for the interface's update while the Pip-Boy is up." };
	// The texture with the Pip-Boy's screen comes from the engine's pool in every frame. 0x00871A50 draws into it only when the open menu is
	// the topmost one or one of three classes of menu exists, and leaves what the pool's last user drew in it otherwise.
	constexpr Address kPipBoyScreen { "texture of the Pip-Boy's screen", 0x011DEC64, "1.4.0.525", "BSRenderedTexture*, 0 between frames" };
	constexpr Address kIsMenuTopmost { "Interface::IsCurrentRenderedMenuTopmost", 0x00707B30, "1.4.0.525", "bool __cdecl(), only reads" };
	constexpr Address kMenuByClass { "Tile::GetMenuByClass", 0x00A09030, "1.4.0.525", "void* __cdecl(unsigned class), only reads" };
	constexpr unsigned kScreenMenus[] = { 1001, 1016, 1059 };
	constexpr Address kTextureGroup { "BSRenderedTexture::GetGroup", 0x00B6B260, "1.4.0.525", "void* __thiscall(), the render targets of the texture" };
	constexpr Address kStartOffscreen { "BSRenderedTexture::StartOffscreen", 0x00B6B8D0, "1.4.0.525",
		"bool __cdecl(int clear, void* group). FORenderedMenu::Draw begins with it (0x007FBB7E)." };
	constexpr Address kStopOffscreen { "end of drawing into a texture", 0x00B6B790, "1.4.0.525", "void __cdecl()" };
	constexpr Address kPlayer { "PlayerCharacter*", 0x011DEA3C, "1.4.0.525",
		"The player. Its cell is at +0x40, a form's id at +0x0C, a cell's flags at +0x24 (bit 0: indoors)." };
	// The fields of view in degrees, and the function that returns the second one:
	// push ebp; mov ebp,esp; push ecx; mov [ebp-4],ecx; mov eax,[ebp-4]; fld [eax+0x674]; mov esp,ebp; pop ebp; ret.
	constexpr uintptr_t kPlayerWorldFov = 0x670, kPlayerHeldFov = 0x674;
	constexpr Address kHeldFov { "PlayerCharacter::Get1stPersonFOV", 0x00874900, "1.4.0.525",
		"thiscall, returns a float. Its eight callers, 0x008747D3 to 0x00875F03, all draw the world or the weapon." };
	constexpr unsigned char kHeldFovCode[] = { 0x55, 0x8B, 0xEC, 0x51, 0x89, 0x4D, 0xFC, 0x8B, 0x45, 0xFC, 0xD9, 0x80, 0x74, 0x06, 0x00, 0x00,
		0x8B, 0xE5, 0x5D, 0xC3 };
	constexpr uintptr_t kReferenceCell = 0x40, kFormId = 0x0C, kCellFlags = 0x24;
	constexpr uint8_t kCellHasWater = 0x02;
	// A cell's and a world space's name for the player (TESFullName, char*, can be null), and the place of a cell outdoors in the grid,
	// a pointer to two int32_t. Checked in the game by New Vegas RTX 1.4.0 (nvse_plugin/src/engine.hpp).
	constexpr uintptr_t kPlaceName = 0x1C, kCellGridPlace = 0x48;
	constexpr uint8_t kCellLikeOutdoors = 0x80;  // a room with the weather and light of the outdoors, such as a walled yard
	constexpr Address kSaveScreenshot { "ScreenShot::TakeScreenShot", 0x00878860, "1.4.0.525",
		"cdecl(const char* path). Saves the back buffer as a bmp file, as the Print Screen key does. No path: ScreenShot<n>.bmp." };
	constexpr Address kScreenshotKeyCall { "call of the screenshot for the Print Screen key", 0x00870545, "1.4.0.525",
		"The only call of TakeScreenShot, in the main loop after the interface is drawn." };
	constexpr Address kTakeSavePicture { "ScreenShot::TakeSaveGameScreenShot", 0x00878F60, "1.4.0.525",
		"cdecl(int* width, int* height, const char* path), returns NiPixelData*. Draws the world once more for the picture in a save. A path also writes it as a bmp file." };
	constexpr Address kNoMessageBoxes { "MessageMenu::DisableMessageMenu", 0x007AA6B0, "1.4.0.525",
		"cdecl(bool). True closes the open message box and holds back further ones, false shows those held back." };
	constexpr uintptr_t kReferencePlace = 0x30;  // 3 floats: the reference's place in the world, the last one is the height
	constexpr uintptr_t kReferencePitch = 0x24;  // float: up and down, in radians, positive is down
	constexpr uintptr_t kReferenceTurn = 0x2C;  // float: the reference's angle around the vertical axis, in radians
	// The sky (src/fallout_shared/sky/sky.cpp and sun.cpp in the decompilation, include/Sky.h and Sun.h). The sun's root node
	// and the moon's disc hang from nodes at the middle of the sky, so the way from the parent to the node is the
	// direction in the sky. Checked in the game by New Vegas RTX 1.4.0 (src/shared/fnv_exe.hpp).
	constexpr Address kWorld { "TES*", 0x011DEA10, "1.4.0.525",
		"The loaded world. Its Sky* is at +0x68, and the room the player is in at +0x34, null outdoors (include/TES.h)." };
	constexpr uintptr_t kWorldRoom = 0x34, kWorldSky = 0x68, kSkySun = 0x28, kSkyMoon = 0x30, kSkyHour = 0xEC;
	constexpr uintptr_t kSunRoot = 0x04, kMoonDisc = 0x10;
	// Sun: its NiDirectionalLight, the light of the sun and at night of the moon. Sun::Update (0x00641830) turns it with the hour
	// and gives it the sunlight colour of the weather. It shines along the first column of its rotation.
	constexpr uintptr_t kSunLight = 0x1C;
	// Sky: its weather, the one it is leaving (null outside a change) and the share of the new one, 0..1 (Sky::UpdateWeather,
	// 0x0063D1D0, and include/Sky.h in the decompilation).
	constexpr uintptr_t kSkyWeather = 0x10, kSkyWeatherBefore = 0x14, kSkyWeatherShare = 0xF4;
	// Sky: its colours now (SkyColor, ten of three floats from +0x3C), with the weather, the hour and lightning in them. The second
	// is the fog's. Without its HDR picture the engine hands the fog on darker, times kSunlightDimmer / 3.75 (0x006339AD).
	constexpr uintptr_t kSkyFogColour = 0x48;
	// While the camera is under water, Sky::UpdateFog (0x0063BCE0) puts the water's fog in the place of the weather's: the
	// distances of the water form, the power 1 and a colour between the form's shallow and deep one. It asks the first two of
	// these. A placed pool of water brings its own height, all other water has that of the cell (FLT_MAX: of its world space).
	constexpr Address kUnderWater { "the camera is below the water of its cell", 0x011C7A59, "1.4.0.525", "One byte, TESWaterSystem." };
	constexpr Address kInPlacedWater { "the camera is in a placed pool of water", 0x011C7A58, "1.4.0.525", "One byte, TESWaterListener." };
	constexpr Address kPlacedWaterHeight { "height of that pool's surface", 0x011C7A5C, "1.4.0.525", "One float." };
	constexpr uintptr_t kCellWaterHeight = 0x50, kCellWorldSpace = 0xC0, kWorldSpaceWaterHeight = 0xCC;
	constexpr Address kWeatherVtable { "TESWeather vtable", 0x0103168C, "1.4.0.525", "" };
	// TESWeather (include/TESWeather.h): 15 data bytes (0 wind, 10 thunder, 11 kind: 1 pleasant, 2 cloudy,
	// 4 rainy, 8 snow) and 6 fog distances (day near and far, night near and far, then two powers).
	constexpr uintptr_t kWeatherData = 0xE0, kWeatherFog = 0xF0;
	// Its colours (uiColorData): 10 kinds with 6 hours each (sunrise, day, sunset, night, noon, midnight), as red, green, blue
	// and an unused byte.
	constexpr uintptr_t kWeatherFogColourByDay = 0x108 + 1 * 24 + 4, kWeatherSunlightByDay = 0x108 + 4 * 24 + 4;
	constexpr uintptr_t kWeatherEvenLightByDay = 0x108 + 3 * 24 + 4;
	// The picture settings of the place and the weather have a factor for the light of the sun or moon. The engine takes it
	// only while it draws its HDR picture, but works it out always.
	// Main::OnIdle_UpdateImageSpace (0x0086FD90) puts the look of a frame together: the look of the place or its override is
	// copied (0x00B8B500), the four modifiers of the weather are collected and mixed in (0x00B8CCB0), those of effects follow.
	constexpr Address kResetLookCall { "call that starts the frame's look from the place's", 0x0086FDBF, "1.4.0.525",
		"call 0x00B8B500, thiscall(ImageSpaceManager*)." };
	constexpr Address kEndWeatherCall { "call that mixes the weather's modifiers into the frame's look", 0x0086FEFF, "1.4.0.525",
		"call 0x00B8CCB0, thiscall(ImageSpaceManager*)." };
	// ImageSpaceManager: the look of the frame, the weather's factors and what it adds, all with the same fields, and the
	// weather's tint. In a look: the colours, and in those the numbers that ISCinematic reads.
	constexpr uintptr_t kLookNow = 0x14, kWeatherFactors = 0xB4, kWeatherAdds = 0x14C, kWeatherTint = 0x224, kLookColours = 0x64;
	constexpr uintptr_t kColourSaturation = 0x00, kColourContrast = 0x08, kColourBrightness = 0x0C, kColourTintShare = 0x1C;
	constexpr Address kSunlightDimmer { "factor on the sunlight (SunlightDimmer of the image space)", 0x011F9190, "1.4.0.525",
		"Written by ImageSpaceManager::ApplyCurrentParameterData (0x00B8B440), read by 0x00B70CC2 and 0x00B7C6D2." };
	// The loaded plugin files, by the first byte of a form id. TESFile: its file name.
	constexpr Address kDataHandler { "TESDataHandler*", 0x011C3F2C, "1.4.0.525", "" };
	constexpr uintptr_t kPluginCount = 0x218, kPlugins = 0x21C, kPluginName = 0x20;
	// NiAVObject: its parent, its flags (bit 0: hidden), its position under the parent, and its rotation (3x3), position and
	// scale in the world.
	constexpr uintptr_t kNodeParent = 0x18, kNodeFlags = 0x30, kNodeLocalPlace = 0x58, kNodeWorldTurn = 0x68, kNodeWorldPlace = 0x8C,
		kNodeWorldScale = 0x98;
	constexpr Address kClimateHours { "sunrise begin, sunrise end, sunset begin, sunset end", 0x011CA9E8, "1.4.0.525",
		"Four floats in hours, written by Sun::Update (0x00641830) in every frame from the climate." };
	constexpr Address kSunFadeHours { "fSunAlphaTransTime", 0x011CCEA8, "1.4.0.525",
		"float: the hours the sun's disc takes to fade in and out. Sun::Update puts the horizon half of it outside the day." };
	constexpr Address kMoonPhase { "moon phase", 0x011CCA80, "1.4.0.525",
		"uint32_t: 0 full, 2 last quarter, 4 new, 6 first quarter. Sky::Update (0x0063AC70) sets it once a day." };
	// The lights of the scene (src/bsshader/shadowscenenode.cpp and include/ShadowSceneNode.h in the decompilation).
	// ShadowSceneNode::AddLight (0x00B5C940) puts every light in, and it stays until RemoveLight (0x00B5CFF0). Being out of
	// view only sets a mark on it. Offsets checked in the game by New Vegas RTX 1.4.0 (nvse_plugin/src/engine.hpp).
	constexpr Address kLightScene { "ShadowSceneNode*", 0x011F91C8, "1.4.0.525", "The scene of the world, index 0." };
	constexpr uintptr_t kSceneLights = 0xB4, kSceneShadowLights = 0xC0;  // lists: { first entry, last entry, count }
	constexpr uintptr_t kListNext = 0x00, kListData = 0x08;              // entry: { next, previous, ShadowSceneLight* }
	constexpr uintptr_t kSceneLightLight = 0xF8;                         // ShadowSceneLight: its NiLight*
	// Large parts of a room that reach across its portals hang in no scene. The portal graph lists them, and
	// ShadowSceneNode::OnVisible (0x00B5F9B0) draws them after the scene's own (BSPortalGraph::GetAlwaysRenderAt 0x00C5B5A0,
	// GetAlwaysRenderArrayCount 0x00C5B5D0).
	constexpr uintptr_t kScenePortals = 0x1E0, kPortalsAlways = 0x40, kPortalsAlwaysCount = 0x48;
	constexpr Address kPointLightVtable { "NiPointLight vtable", 0x0109DD0C, "1.4.0.525", "The sun is an NiDirectionalLight." };
	// NiLight: the dimmer (float), the colour (3 floats) and, in the red of the specular colour, the radius.
	constexpr uintptr_t kLightDimmer = 0xC4, kLightColour = 0xD4, kLightRadius = 0xE0;
	constexpr float kLightOffDimmer = 0.05f;  // below it the engine takes a light as off (0x00B5D300)
	// What the player carries hangs below the player's body or, seen through the eyes, below the arms. TESObjectREFR: a
	// pointer at +0x64 whose +0x14 is the body's root node. PlayerCharacter: the arms' root node and, not 0 in third person,
	// a byte (include/PlayerCharacter.h, checked in the game by New Vegas RTX 1.4.0).
	constexpr uintptr_t kReferenceModel = 0x64, kModelRoot = 0x14, kPlayerArms = 0x694, kPlayerThirdPerson = 0x64A;
	constexpr Address kWorldView { "SceneGraph* of the world", 0x011DEB7C, "1.4.0.525",
		"Its NiCamera* is at +0xAC. A camera looks along the first column of its rotation." };
	constexpr uintptr_t kViewCamera = 0xAC;
	// NiAVObject: a pointer to the sphere around it in the world, centre and radius. NiCamera: how far it sees to the left,
	// right, top and bottom at a distance of 1 (include/NiAVObject.h and NiCamera.h in the decompilation).
	constexpr uintptr_t kNodeBound = 0x20, kCameraSides = 0xDC;
	// The engine's collection of what a frame draws (src/bsshader/bsshaderutil.cpp and bsmultiboundnode in the decompilation).
	// BSShaderUtil::AccumulateScene (0x00B6BEE0) calls slot 18 of the culling object's table with a camera and a scene. Every
	// shape found goes through slot 19 to the draw list: NiGeometry::OnVisible (0x00A7FD90) is a jump to it.
	constexpr Address kCullScene { "BSCullingProcess vtable, slot 18", 0x0101E334, "1.4.0.525",
		"0x00C4F070, thiscall(NiCamera*, NiAVObject* scene, NiVisibleArray*): collects a scene." };
	constexpr Address kCullObject { "BSCullingProcess vtable, slot 17", 0x0101E330, "1.4.0.525",
		"0x00C4EE90, thiscall(NiAVObject*): an object and what hangs below it. In mode 3 with plane mask 0 without a view test." };
	constexpr Address kCullShape { "BSCullingProcess vtable, slot 19", 0x0101E338, "1.4.0.525",
		"0x00C4F1D0, thiscall(NiGeometry*): puts a shape on the draw list." };
	constexpr uintptr_t kCullerPlanes = 0x8C, kCullerMode = 0x90, kViewCuller = 0xB4;  // kViewCuller: in the world's SceneGraph
	// A shape on its way to the draw list puts each of its render passes there through slot 35 of the batch renderer's table
	// (src/bsshader/bsbatchrenderer.cpp in the decompilation). A pass: the shape, its number (uint16_t) at +4, whether it is the
	// shape's first at +7. The numbers have names in the engine (0x00B53400): 306 to 329 are BSSM_DIFFUSEPT2* and
	// BSSM_DIFFUSEPT3*, 346 to 375 BSSM_2x_SPECULAR*. All of them only add the light of further lamps to a shape drawn before.
	// 594 to 598 are BSSM_FOG*, which lay the fog's colour over such a shape.
	constexpr Address kAddPass { "BSBatchRenderer vtable, slot 35", 0x010B7E54, "1.4.0.525",
		"0x00B99C90, thiscall(RenderPass*, uint32_t number, 0 for the pass's own): puts a pass on the draw list." };
	constexpr uintptr_t kPassNumber = 0x04, kPassFirst = 0x07;
	constexpr uint32_t kMoreLampsFirst = 306, kMoreLampsLast = 329, kHighlightsFirst = 346, kHighlightsLast = 375;
	constexpr uint32_t kFogFirst = 594, kFogLast = 598;
	constexpr uint32_t kCullerTakeAll = 3;
	constexpr Address kTwoThreadDrawing { "bMTRendering", 0x011F94B4, "1.4.0.525", "bool, 0 unless the INI turns it on." };
	// TESObjectCELL: the lock of its object list (owner's thread id first) and the list, { TESObjectREFR*, next entry* }.
	constexpr uintptr_t kCellLock = 0x80, kCellObjects = 0xAC;
	constexpr Address kLockCell { "TESObjectCELL::CellRefLockEnter", 0x00541AC0, "1.4.0.525", "thiscall()" };
	constexpr Address kUnlockCell { "TESObjectCELL::CellRefLockLeave", 0x00541AE0, "1.4.0.525", "thiscall()" };
	constexpr uintptr_t kFormType = 0x04;  // one byte
	constexpr uint8_t kPlacedObject = 58;  // a placed object, not a person (59), a creature (60) or a projectile
	constexpr uintptr_t kReferenceBase = 0x20;  // TESObjectREFR: the form it is a copy of (include/PlacedObjectInfo.h)
	constexpr uint8_t kLampForm = 30;  // TESObjectLIGH (include/ENUM_FORM_ID.h)
	// NiGeometry: its alpha and shader properties and its skin (include/NiGeometry.h, NiPropertyState.h, BSShaderProperty.h).
	constexpr uintptr_t kShapeAlpha = 0x9C, kShapeShader = 0xA8, kShapeData = 0xB8, kShapeSkin = 0xBC;
	// NiGeometryData: how many vertices, the sphere around them, and where they are. In NiTriShapeData the number of indices and
	// the triangles, in NiTriStripsData the number of strips, their lengths and their indices (include/NiGeometryData.h,
	// NiTriShapeData.h and NiTriStripsData.h in the decompilation).
	constexpr uintptr_t kDataBound = 0x10, kDataKeep = 0x38;  // one byte: what stays in memory after the upload
	constexpr uint8_t kKeepCorners = 0x01;
	constexpr uintptr_t kDataVertexCount = 0x08, kDataVertices = 0x20, kDataTriangleIndices = 0x44, kDataTriangles = 0x48;
	constexpr uintptr_t kDataStripCount = 0x44, kDataStripLengths = 0x48, kDataStrips = 0x4C;
	// The engine deletes the vertices and triangles of a still shape once they are on the card. The first slot of a table is the
	// function that deletes the object.
	constexpr Address kLetGoCall { "call that deletes a still shape's vertices after their upload", 0x00E7447D, "1.4.0.525",
		"0x00E6FA90, thiscall(NiGeometryData*, NiSkinInstance*, NiSkinPartition*), from the renderer's upload of waiting shapes." };
	constexpr Address kTriShapeDataVtable { "NiTriShapeData vtable", 0x0109DAC4, "1.4.0.525", "slot 0: 0x00A7B920, thiscall(unsigned)" };
	constexpr Address kTriStripsDataVtable { "NiTriStripsData vtable", 0x0109D8AC, "1.4.0.525", "slot 0: 0x00A761A0, thiscall(unsigned)" };
	// NiObject, slot 3 of its table: IsSceneNode, thiscall(), the object itself when it is a node. NiNode: its children, as a
	// pointer to the first one and how many places there are (include/NiObject.h, NiNode.h and NiTArray.h).
	constexpr uintptr_t kIsNodeSlot = 3, kNodeChildren = 0xA0, kNodeChildCount = 0xA6;
	constexpr uintptr_t kAlphaFlags = 0x18, kShaderKind = 0x1C;  // alpha flags: 16 bits, bit 0 blends
	constexpr Address kTriShapeVtable { "NiTriShape vtable", 0x0109D454, "1.4.0.525", "" };
	constexpr Address kTriStripsVtable { "NiTriStrips vtable", 0x0109CD44, "1.4.0.525", "" };
	// What makes a shape a card that imitates light or fog. NiObjectNET: its name and its first controller. The shader
	// property's kind and first flags, and the blend factors of an alpha property (include/NiAlphaProperty.h). Offsets and
	// values checked in the game by New Vegas RTX 1.4.0 (src/comp/game/scene_graph.hpp and nvse_plugin/src/engine.hpp).
	constexpr uintptr_t kObjectName = 0x08, kObjectController = 0x0C, kControllerNext = 0x30, kShapeLastProperty = 0xB4, kShaderFlags = 0x20;
	constexpr uint32_t kUnlitShader = 0x15;         // BSShaderNoLightingProperty
	constexpr uint32_t kLitShader = 8;              // BSShaderPPLightingProperty, also of the ground
	// Of a lit shader property: for how many textures it has room (uint16_t). SetLandscapeTextureSet (0x00B68660) makes room for
	// ten paints on every tile of the near ground. The count at 0xC8 is the paints less one, so it is 0 on a tile of one paint.
	constexpr uintptr_t kShaderTextureRoom = 0xA8;
	constexpr uint16_t kGroundTextureRoom = 10;
	constexpr uint32_t kRefracts = 1u << 15, kRefractsLikeFire = 1u << 16, kDecal = 1u << 26, kDynamicDecal = 1u << 27;
	// The second word of the flags. BGSTerrainChunk sets the flag 33 on the distant land.
	constexpr uintptr_t kShaderMoreFlags = 0x24;
	constexpr uint32_t kDistantLand = 1u << 1;
	// How solid a shape is, from 0 to 1: its material together with its fade, and the fade alone. BSFadeNode moves the fade while
	// an object comes into the picture or leaves it (BSShaderProperty.h, fAlpha and fFadeAlpha).
	constexpr uintptr_t kShaderOpacity = 0x28, kShaderFade = 0x2C;
	constexpr Address kBlurActive { "ImageSpaceEffectDepthOfField vtable, IsActive", 0x010BC428, "1.4.0.525",
		"0x00BD6AB0, thiscall() -> bool, asked in every frame before the blur is drawn. The blur reads the depth of the scene." };
	constexpr uint32_t kFollowsDaylight = 1u << 29;  // External_Emittance: as bright as the light outdoors
	constexpr uint32_t kFadesFromTheSide = 1u << 6;  // Use_Falloff: the thinner the flatter it is seen
	constexpr unsigned kBlendOne = 0, kBlendAlpha = 6, kBlendInverseAlpha = 7;
	constexpr uint8_t kStaticForm = 32;  // TESObjectSTAT
	constexpr uint8_t kStaticCollectionForm = 33;  // BGSStaticCollection, several statics joined into one model
	constexpr uint8_t kActivatorForm = 21;  // TESObjectACTI
	// The engine looks this shape up by its name, so the Pip-Boys of mods have the same one.
	constexpr char kPipBoyLightShell[] = "PipboyLightEffect";
	constexpr Address kFindReference { "TESObjectREFR::FindReferenceFor3D", 0x0056F930, "1.4.0.525",
		"cdecl(NiAVObject*) -> TESObjectREFR*, the object a part of the scene belongs to, or null "
		"(src/fallout_shared/tesobjectrefr.cpp in the decompilation)." };
	constexpr Address kBillboardVtable { "NiBillboardNode vtable", 0x0102BF44, "1.4.0.525", "Read from the exe's class information." };
	constexpr Address kTextureTransformVtable { "NiTextureTransformController vtable", 0x01098184, "1.4.0.525", "As above." };
	constexpr Address kTextureCoordinatesVtable { "NiUVController vtable", 0x01098064, "1.4.0.525", "As above." };
	constexpr Address kSegmentedShapeVtable { "BSSegmentedTriShape vtable", 0x0109E834, "1.4.0.525", "" };
	// A shape's own glow on its way to the shader. ShadowLightShader::SetupGeometryConstants_AmbientEmittance (0x00B7BA70) runs
	// for each shape drawn with the engine's lit shaders. For a shader with a glow map it calls the routine at 0x00C03180,
	// which hands the glow over in a constant of its own. For any other it calls the one at 0x00C03010, which adds the glow to
	// the even light. Both are stdcall(NiMaterialProperty*), and these are their only callers.
	constexpr Address kGlowMapCall { "call that hands over the glow of a shape with a glow map", 0x00B7BB17, "1.4.0.525",
		"src/staging/blk_00b60000_o2.cpp in the decompilation (ApplySourceColor)." };
	constexpr Address kAddGlowCall { "call that adds a shape's glow to the even light", 0x00B7BB23, "1.4.0.525",
		"As above (AccumulateLightColor)." };
	// The pass that is drawn, with its shape at +0. BSBatchRenderer::RenderPassImmediately (0x00B994F0) writes it before each
	// one. The passes whose names end in Opt (202, 209, 252, 253, 258) have a setup of their own without the routine above.
	constexpr Address kDrawnPass { "BSShaderManager's current RenderPass*", 0x011F91E0, "1.4.0.525",
		"src/bsshader/bsbatchrenderer.cpp in the decompilation." };
	// An unlit shape's colour on its way to the shader. BSShaderNoLighting::SetupGeometryConstants_MaterialColor (0x00BC6FE0,
	// thiscall(BSShaderNoLightingProperty*, NiMaterialProperty*)) writes the material's glow colour to kUnlitColour. It
	// multiplies it by the strength only while the engine draws its HDR picture, or when the colour is below 0.1 in each part.
	constexpr Address kUnlitColourCall { "call that hands over the colour of an unlit shape", 0x00BC9B15, "1.4.0.525",
		"src/bsshader/bsshadernolighting.cpp in the decompilation (UpdateMaterialColor). Its only caller." };
	constexpr Address kUnlitColour { "colour of an unlit shape", 0x01202010, "1.4.0.525", "Four floats, the last one is the opacity." };
	constexpr Address kGlowMapColour { "colour that a shape's glow map is multiplied by (EmittanceColor)", 0x011FA270, "1.4.0.525",
		"Four floats. Written by 0x00C03180, which multiplies it by the material's strength only for the HDR picture." };
	constexpr Address kHdrPicture { "the engine draws its HDR picture", 0x011F941E, "1.4.0.525", "One byte." };
	// The colour of the even light that the function above hands to the pixel shader, three floats.
	constexpr Address kEvenLight { "colour of the even light (AmbientColor)", 0x011FA0C0, "1.4.0.525", "Written by 0x00B70B6B and 0x00B78AB1." };
	// Where ShadowLightShader, which draws the ground and every lit object, asks for the fog (BSFogProperty: colour +0x20,
	// near +0x2C, far +0x30, power +0x60). The function returns the member at kSceneFog of the scene kLightScene points to. The
	// shaders cover a thing at the distance d with the share ((d - near) / (far - near)) ^ power of the colour.
	constexpr Address kGetFog { "BSShaderManager::GetFogProperty", 0x00B55520, "1.4.0.525", "cdecl, the scene's index." };
	constexpr Address kFogCallOfPass { "call that gets the fog for a shader", 0x00B7B539, "1.4.0.525", "In 0x00B7B450." };
	constexpr Address kFogCallOfShape { "call that gets the fog for a shape", 0x00B7C3AB, "1.4.0.525", "In 0x00B7C3A0." };
	constexpr uintptr_t kFogColour = 0x20, kFogNear = 0x2C, kFogFar = 0x30, kFogPower = 0x60, kFogSize = 0x64;
	constexpr uintptr_t kSceneFog = 0x134;
	// NiMaterialProperty: its glow colour, a pointer to a colour that replaces it (the light outdoors, for example) or null, and
	// the strength.
	constexpr uintptr_t kMaterialGlow = 0x28, kMaterialGlowSource = 0x34, kMaterialGlowStrength = 0x40;
	// Setting: { vtable, value at +4, const char* "name:Section" at +8 }. Collection list node: { Setting*, next* }.
	constexpr uintptr_t kSettingValue = 0x04, kSettingName = 0x08, kCollectionList = 0x10C;
}
