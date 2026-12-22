# Creates /Game/QL/M_Q3UE5 (r_ue5Graphics 1, r_realism 1): the Quake map surface lit like UE5 but in the map's own light.
#  - the baked light (Base x Lightmap x vertex color x AO) stays the main light (Quake maps have no real light sources)
#  - the light grid's direction and directed share (QLLightGrid, per vertex in UV2 = dir.xy, UV3 = dir.z, share) light
#    the normal map: relief that follows the map's real light, and specular highlights that move with the eye
#  - Base x HDDiffuse as base color for the scene lights (lamps and lava as real lights with shadows, explosions),
#    normal, roughness and metalness for them and for the screen space reflections
#  - Quake's dynamic lights (MPC_QLLights) and fog volumes like the other Quake materials
#  - DetailTex x DetailStrength (r_realism): a fine tiling relief on top (DetailScale repeats per texture repeat), so a
#    surface seen from up close is not just a smeared low resolution image; 0 = off (r_ue5Graphics)
# /Game/QL/M_Q3UE5Masked: the same, see-through where the Quake image's alpha is low (grates), two-sided (r_realism).
# /Game/QL/M_QLLens (r_realism): post process after the tone mapping, the bodycam lens: the picture bulges out in the
#    middle and is squeezed at the edges (Strength 0 = straight), the corners stay filled.
# /Game/QL/M_SDFProxy: the r_lumenSun light proxies (archived).
# Run: UnrealEditor-Cmd.exe bfa2.uproject -run=pythonscript -script="<this file>" -unattended -nullrhi
import os
import unreal

# the helpers of CreateQuakeMapSupport.py (only its definitions, not the part that rebuilds every material)
_support = os.path.join(os.path.dirname(os.path.abspath(__file__)), "CreateQuakeMapSupport.py")
with open(_support, encoding="utf-8") as f:
    _source = f.read()
exec(compile(_source.split("\nLIGHTS = make_light_collection()")[0], _support, "exec"))

# the normal of the Quake texture plus the fine detail relief (both tangent space, -1..1)
NORMAL_CODE = """float3 n = NormalTex * 2.0 - 1.0;
float2 d = (Detail.xy * 2.0 - 1.0) * Strength;
return normalize(float3((n.xy + d) * Scale, n.z));"""

RELIEF_CODE = """float3 n = normalize(N);
float3 l = normalize(L + float3(0, 0, 0.0001));
float3 v = normalize(V + float3(0, 0, 0.0001));
float share = saturate(Directed);
// relief: the normal map against the map's light direction (1 = as baked), plus the cavities in every light
float bump = clamp(saturate(dot(n, l)) / max(l.z, 0.25), 0.2, 2.2);
float cav = saturate(n.z * n.z * 1.15);
// the cavities darken a little, the whole keeps Quake's brightness (bumpy surfaces average below 1: lifted back)
float shade = lerp(1.0, bump, saturate(Relief * share)) * lerp(1.0, cav, saturate(Relief * 0.35));
shade *= 1.0 + 0.12 * saturate(Relief);
// specular highlight of the directed light (moves with the eye)
float gloss = 1.0 - saturate(Rough);
float3 h = normalize(l + v);
float spec = pow(saturate(dot(n, h)), lerp(8.0, 120.0, gloss)) * gloss * gloss * Spec * (0.25 + share);
return float2(shade, spec);"""

COMBINE_CODE = """float3 specColor = lerp(float3(0.55, 0.55, 0.55), Tinted * 1.6, Metal);
return (Baked * Shade.x + Light * specColor * Shade.y) * Brightness;"""

# barrel distortion with the frame kept full: a pixel at radius r shows the picture at r * (1 + k r^2) / (1 + k rmax^2)
LENS_CODE = """float aspect = Size.x / max(Size.y, 1.0);
float2 c = UV - 0.5;
float2 a = c * float2(aspect, 1.0);
float r2 = dot(a, a);
float rmax2 = 0.25 * (aspect * aspect + 1.0);
float k = Strength * 0.28;
float s = (1.0 + k * r2) / (1.0 + k * rmax2);
return 0.5 + c * s;"""


def make_ue5_material(mpc, name, masked):
    path = "/Game/QL/" + name
    if LIB.does_asset_exist(path):
        LIB.delete_asset(path)
    material = ASSETS.create_asset(name, "/Game/QL", unreal.Material, unreal.MaterialFactoryNew())
    material.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    material.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED if masked else unreal.BlendMode.BLEND_OPAQUE)
    material.set_editor_property("two_sided", masked)

    uv0 = expression(material, unreal.MaterialExpressionTextureCoordinate, -2400, -400)
    uv = multiply(material, uv0, "", vector2(material, "TcScale", (1.0, 1.0), -2600, -250), "", -2100, -350)
    base = texture_param(material, "Base", -1700, -600, uv, False)
    normal_tex = texture_param(material, "NormalTex", -1700, -300, uv, True)
    rma = texture_param(material, "RMA", -1700, 0, uv, True)
    detail_uv = multiply(material, uv, "", scalar(material, "DetailScale", 8.0, -2300, -150), "", -2000, -150)
    detail = texture_param(material, "DetailTex", -1700, -150, detail_uv, True)
    uv1 = expression(material, unreal.MaterialExpressionTextureCoordinate, -2000, 300)
    uv1.set_editor_property("coordinate_index", 1)
    lightmap = texture_param(material, "Lightmap", -1700, 300, uv1, False)
    color = expression(material, unreal.MaterialExpressionVertexColor, -1700, 600)
    tint = expression(material, unreal.MaterialExpressionVectorParameter, -1700, 750)
    tint.set_editor_property("parameter_name", "Tint")
    tint.set_editor_property("default_value", unreal.LinearColor(1.0, 1.0, 1.0, 1.0))

    # the light grid per vertex: UV2 = direction x, y; UV3 = direction z, directed share
    uv2 = expression(material, unreal.MaterialExpressionTextureCoordinate, -2400, 1000)
    uv2.set_editor_property("coordinate_index", 2)
    uv3 = expression(material, unreal.MaterialExpressionTextureCoordinate, -2400, 1150)
    uv3.set_editor_property("coordinate_index", 3)
    dir_code = custom(material, "return float3(A.x, A.y, B.x);", ["A", "B"], unreal.CustomMaterialOutputType.CMOT_FLOAT3, -2100, 1050)
    MEL.connect_material_expressions(uv2, "", dir_code, "A")
    MEL.connect_material_expressions(uv3, "", dir_code, "B")
    share = custom(material, "return B.y;", ["B"], unreal.CustomMaterialOutputType.CMOT_FLOAT1, -2100, 1200)
    MEL.connect_material_expressions(uv3, "", share, "B")
    to_tangent = expression(material, unreal.MaterialExpressionTransform, -1800, 1050)
    to_tangent.set_editor_property("transform_source_type", unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD)
    to_tangent.set_editor_property("transform_type", unreal.MaterialVectorCoordTransform.TRANSFORM_TANGENT)
    MEL.connect_material_expressions(dir_code, "", to_tangent, "")
    cam = expression(material, unreal.MaterialExpressionCameraVectorWS, -2100, 1350)
    cam_tangent = expression(material, unreal.MaterialExpressionTransform, -1800, 1350)
    cam_tangent.set_editor_property("transform_source_type", unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD)
    cam_tangent.set_editor_property("transform_type", unreal.MaterialVectorCoordTransform.TRANSFORM_TANGENT)
    MEL.connect_material_expressions(cam, "", cam_tangent, "")

    normal = custom(material, NORMAL_CODE, ["NormalTex", "Detail", "Strength", "Scale"], unreal.CustomMaterialOutputType.CMOT_FLOAT3, -1300, -250)
    MEL.connect_material_expressions(normal_tex, "RGB", normal, "NormalTex")
    MEL.connect_material_expressions(detail, "RGB", normal, "Detail")
    MEL.connect_material_expressions(scalar(material, "DetailStrength", 0.0, -1600, -100), "", normal, "Strength")
    # how steep the relief is (1 = as made from the texture; r_realism flattens it, real sunlight made it look harsh)
    MEL.connect_material_expressions(scalar(material, "NormalScale", 1.0, -1600, -50), "", normal, "Scale")

    rough = multiply(material, rma, "R", scalar(material, "RoughScale", 1.0, -1500, 150), "", -1300, 150)
    relief = custom(material, RELIEF_CODE, ["N", "L", "V", "Rough", "Directed", "Relief", "Spec"],
                    unreal.CustomMaterialOutputType.CMOT_FLOAT2, -1100, 900)
    MEL.connect_material_expressions(normal, "", relief, "N")
    MEL.connect_material_expressions(to_tangent, "", relief, "L")
    MEL.connect_material_expressions(cam_tangent, "", relief, "V")
    MEL.connect_material_expressions(rough, "", relief, "Rough")
    MEL.connect_material_expressions(share, "", relief, "Directed")
    MEL.connect_material_expressions(scalar(material, "Relief", 1.0, -1400, 1250), "", relief, "Relief")
    MEL.connect_material_expressions(scalar(material, "SpecStrength", 1.0, -1400, 1350), "", relief, "Spec")

    tinted = multiply(material, base, "RGB", tint, "RGB", -1200, -600)
    lit = multiply(material, lightmap, "RGB", color, "RGB", -1200, 400)
    baked = multiply(material, tinted, "", lit, "", -1000, -200)
    baked_ao = multiply(material, baked, "", rma, "B", -850, -100)
    combine = custom(material, COMBINE_CODE, ["Baked", "Light", "Tinted", "Shade", "Metal", "Brightness"],
                     unreal.CustomMaterialOutputType.CMOT_FLOAT3, -600, 200)
    MEL.connect_material_expressions(baked_ao, "", combine, "Baked")
    MEL.connect_material_expressions(lit, "", combine, "Light")
    MEL.connect_material_expressions(tinted, "", combine, "Tinted")
    MEL.connect_material_expressions(relief, "", combine, "Shade")
    MEL.connect_material_expressions(rma, "G", combine, "Metal")
    MEL.connect_material_expressions(scalar(material, "Brightness", 1.0, -900, 450), "", combine, "Brightness")
    emissive = combine

    # Quake's dynamic lights on top, through the relief
    names = ["WP", "N", "On"] + ["P%d" % i for i in range(8)] + ["C%d" % i for i in range(8)]
    light = custom(material, DLIGHT_CODE, names, unreal.CustomMaterialOutputType.CMOT_FLOAT3, -900, 1700)
    MEL.connect_material_expressions(expression(material, unreal.MaterialExpressionWorldPosition, -1300, 1600), "", light, "WP")
    MEL.connect_material_expressions(expression(material, unreal.MaterialExpressionVertexNormalWS, -1300, 1650), "", light, "N")
    MEL.connect_material_expressions(collection_param(material, mpc, "DLOn", -1300, 1700), "", light, "On")
    for i in range(8):
        MEL.connect_material_expressions(collection_param(material, mpc, "DL%d" % i, -1300, 1800 + i * 60), "", light, "P%d" % i)
        MEL.connect_material_expressions(collection_param(material, mpc, "DC%d" % i, -1300, 2300 + i * 60), "", light, "C%d" % i)
    dl = multiply(material, tinted, "", light, "", -500, 1600)
    total = expression(material, unreal.MaterialExpressionAdd, -300, 400)
    MEL.connect_material_expressions(emissive, "", total, "A")
    MEL.connect_material_expressions(dl, "", total, "B")
    emissive = total

    emissive, amount = fogged(material, emissive, "color", 0, 400)
    MEL.connect_material_property(emissive, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    diffuse = multiply(material, tinted, "", scalar(material, "HDDiffuse", 0.25, -900, -800), "", -600, -750)
    clear = expression(material, unreal.MaterialExpressionOneMinus, -450, -850)
    MEL.connect_material_expressions(amount, "", clear, "")
    diffuse = multiply(material, diffuse, "", clear, "", -300, -800)
    MEL.connect_material_property(diffuse, "", unreal.MaterialProperty.MP_BASE_COLOR)
    MEL.connect_material_property(normal, "", unreal.MaterialProperty.MP_NORMAL)
    MEL.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    MEL.connect_material_property(rma, "G", unreal.MaterialProperty.MP_METALLIC)
    if masked:
        # Quake's alphaFunc GE128: see-through below half
        material.set_editor_property("opacity_mask_clip_value", 0.5)
        MEL.connect_material_property(base, "A", unreal.MaterialProperty.MP_OPACITY_MASK)
    MEL.recompile_material(material)
    LIB.save_asset(path)
    unreal.log("Saved " + path)


def blendable_after_tonemapping():
    for name in ("BL_SCENE_COLOR_AFTER_TONEMAPPING", "BL_AFTER_TONEMAPPING"):
        if hasattr(unreal.BlendableLocation, name):
            return getattr(unreal.BlendableLocation, name)
    raise RuntimeError("no after-tonemapping blendable location in this engine")


def make_lens_material():
    name = "M_QLLens"
    path = "/Game/QL/" + name
    if LIB.does_asset_exist(path):
        LIB.delete_asset(path)
    material = ASSETS.create_asset(name, "/Game/QL", unreal.Material, unreal.MaterialFactoryNew())
    material.set_editor_property("material_domain", unreal.MaterialDomain.MD_POST_PROCESS)
    material.set_editor_property("blendable_location", blendable_after_tonemapping())
    screen = expression(material, unreal.MaterialExpressionScreenPosition, -900, 0)
    size = expression(material, unreal.MaterialExpressionViewSize, -900, 150)
    lens = custom(material, LENS_CODE, ["UV", "Size", "Strength"], unreal.CustomMaterialOutputType.CMOT_FLOAT2, -600, 0)
    MEL.connect_material_expressions(screen, "ViewportUV", lens, "UV")
    MEL.connect_material_expressions(size, "", lens, "Size")
    MEL.connect_material_expressions(scalar(material, "Strength", 0.5, -900, 300), "", lens, "Strength")
    scene = expression(material, unreal.MaterialExpressionSceneTexture, -300, 0)
    scene.set_editor_property("scene_texture_id", unreal.SceneTextureId.PPI_POST_PROCESS_INPUT0)
    scene.set_editor_property("filtered", True)
    MEL.connect_material_expressions(lens, "", scene, "UVs")
    MEL.connect_material_property(scene, "Color", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    MEL.recompile_material(material)
    LIB.save_asset(path)
    unreal.log("Saved " + path)


def make_sdf_proxy_material():
    """/Game/QL/M_SDFProxy: the r_lumenSun light proxies of /Game/MapSDF (never drawn, only seen by Lumen): lit, the base
    color from the vertex colors (each surface's average Quake texture color)."""
    name = "M_SDFProxy"
    path = "/Game/QL/" + name
    if LIB.does_asset_exist(path):
        material = unreal.load_asset(path)
        MEL.delete_all_material_expressions(material)
    else:
        material = ASSETS.create_asset(name, "/Game/QL", unreal.Material, unreal.MaterialFactoryNew())
    material.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    color = expression(material, unreal.MaterialExpressionVertexColor, -400, 0)
    MEL.connect_material_property(color, "RGB", unreal.MaterialProperty.MP_BASE_COLOR)
    rough = expression(material, unreal.MaterialExpressionConstant, -400, 200)
    rough.set_editor_property("r", 0.85)
    MEL.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    MEL.recompile_material(material)
    LIB.save_asset(path)
    unreal.log("Saved " + path)


_mpc = unreal.load_asset(MPC_PATH)
make_ue5_material(_mpc, "M_Q3UE5", False)
make_ue5_material(_mpc, "M_Q3UE5Masked", True)
make_lens_material()
make_sdf_proxy_material()
