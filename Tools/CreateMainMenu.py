# The start level /Game/Maps/MainMenu: an empty world whose game mode (QLMenuGameMode) only shows the main menu.
# Run: UnrealEditor-Cmd.exe bfa2.uproject -run=pythonscript -script="<this file>" -unattended
import unreal

LEVEL = "/Game/Maps/MainMenu"
LIB = unreal.EditorAssetLibrary
if LIB.does_asset_exist(LEVEL):
    LIB.delete_asset(LEVEL)
world = unreal.EditorLoadingAndSavingUtils.new_blank_map(False)
settings = world.get_world_settings()
settings.set_editor_property("default_game_mode", unreal.load_class(None, "/Script/bfa2.QLMenuGameMode"))
settings.set_editor_property("force_no_precomputed_lighting", True)
if unreal.EditorLoadingAndSavingUtils.save_map(world, LEVEL):
    unreal.log("Saved " + LEVEL)
else:
    unreal.log_error("Could not save " + LEVEL)
