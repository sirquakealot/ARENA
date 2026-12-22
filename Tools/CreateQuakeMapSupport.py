# Creates what loading Quake III / Quake Live maps at runtime needs (AQLBspMap, QLQuakeAssets, QLMd3):
#  - /Game/QL/M_Q3Opaque, M_Q3Masked, M_Q3Translucent, M_Q3Additive, M_Q3Modulate: unlit,
#    Base (UV0, animated by TcScale / TcScroll / TcRotate or reflected with EnvMix) x Lightmap (UV1)
#    x vertex color x Brightness x Tint (RGBA, effects fade and color with it) x wave (WaveBase + WaveAmp *
#    f(WavePhase + time * WaveFreq), f by WaveForm: 0 sin, 1 triangle, 2 square, 3 sawtooth, 4 inverse sawtooth),
#    one material per Quake blend mode; each shader stage is drawn as its own layer
#    Fog (Quake fog volumes, fogparms): FogColor (RGB as drawn, A 1 = in a fog volume), FogPlane (the plane the fog
#    is seen through: normal xyz pointing out of the fog, w distance, cm; all 0 = no such plane), FogDistance (cm at
#    which the fog hides everything); the part of the view ray inside the fog decides how much of FogColor covers it
#  - /Game/QL/MPC_QLLights: up to 8 dynamic lights (DL0-7 position + radius, DC0-7 color, DLOn) that the opaque and
#    masked materials add on top (Quake's dlights on map walls; QLDynamicLights fills it, r_dynamicLight 2)
#  - /Game/QL/M_Q3HD, M_Q3HDMasked (r_hdTextures): lit PBR for the HD texture packs (HD/hd_textures.txt): the
#    map's own light (Base x Lightmap x vertex color x AO x the normal map's cavities) as emissive, Base x HDDiffuse as
#    base color for the scene lights (explosions, rockets, the sky light), Normal (linear RGB, DirectX), RMA = roughness,
#    metalness, ambient occlusion
#  - /Game/Maps/Q3Map: an empty level with the Quake map actor (the map comes with ?bsp=<name>)
# No Quake files are imported: images, maps, models and sounds are read from the Quake Live install at runtime.
# Run: UnrealEditor-Cmd.exe bfa2.uproject -run=pythonscript -script="<this file>" -unattended -nullrhi
import unreal

ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
MEL = unreal.MaterialEditingLibrary
LIB = unreal.EditorAssetLibrary
WHITE = unreal.load_asset("/Engine/EngineResources/WhiteSquareTexture")

UV_CODE = """float2 uv = UV * Scale + Scroll * T;
float a = radians(Rot * T);
float s = sin(a);
float c = cos(a);
uv -= 0.5;
uv = float2(uv.x * c - uv.y * s, uv.x * s + uv.y * c) + 0.5;
float3 r = reflect(-CamVec, N);
float2 env = float2(0.5 + r.y * 0.5, 0.5 - r.z * 0.5);
return lerp(uv, env, EnvMix);"""

WAVE_CODE = """float x = frac(WavePhase + T * WaveFreq);
float f = sin(6.2831853 * x);
if (Form > 0.5 && Form < 1.5) f = x < 0.25 ? x * 4.0 : (x < 0.75 ? 2.0 - x * 4.0 : x * 4.0 - 4.0);
else if (Form > 1.5 && Form < 2.5) f = x < 0.5 ? 1.0 : -1.0;
else if (Form > 2.5 && Form < 3.5) f = x;
else if (Form > 3.5) f = 1.0 - x;
return WaveBase + WaveAmp * f;"""


DLIGHT_CODE = """float3 sum = 0;
float4 P[8] = { P0, P1, P2, P3, P4, P5, P6, P7 };
float4 C[8] = { C0, C1, C2, C3, C4, C5, C6, C7 };
for (int i = 0; i < 8; i++)
{
    if (P[i].w > 0)
    {
        float3 d = P[i].xyz - WP;
        float dist = length(d);
        float att = saturate(1.0 - dist / P[i].w);
        att *= att;
        float facing = saturate(dot(N, d / max(dist, 0.01)) * 0.7 + 0.3);
        sum += C[i].rgb * att * facing;
    }
}
return sum * On;"""

MPC_PATH = "/Game/QL/MPC_QLLights"


def make_light_collection():
    # reused when it exists (the materials reference it, so it cannot be deleted)
    if LIB.does_asset_exist(MPC_PATH):
        mpc = unreal.load_asset(MPC_PATH)
    else:
        mpc = ASSETS.create_asset("MPC_QLLights", "/Game/QL", unreal.MaterialParameterCollection, unreal.MaterialParameterCollectionFactoryNew())
    vectors = []
    for prefix in ("DL", "DC"):
        for i in range(8):
            param = unreal.CollectionVectorParameter()
            param.set_editor_property("parameter_name", prefix + str(i))
            param.set_editor_property("default_value", unreal.LinearColor(0.0, 0.0, 0.0, 0.0))
            vectors.append(param)
    mpc.set_editor_property("vector_parameters", vectors)
    on = unreal.CollectionScalarParameter()
    on.set_editor_property("parameter_name", "DLOn")
    on.set_editor_property("default_value", 0.0)
    mpc.set_editor_property("scalar_parameters", [on])
    LIB.save_asset(MPC_PATH)
    unreal.log("Saved " + MPC_PATH)
    return mpc


def expression(material, cls, x, y):
    return MEL.create_material_expression(material, cls, x, y)


def multiply(material, a, a_pin, b, b_pin, x, y):
    node = expression(material, unreal.MaterialExpressionMultiply, x, y)
    MEL.connect_material_expressions(a, a_pin, node, "A")
    MEL.connect_material_expressions(b, b_pin, node, "B")
    return node


def scalar(material, name, default, x, y):
    node = expression(material, unreal.MaterialExpressionScalarParameter, x, y)
    node.set_editor_property("parameter_name", name)
    node.set_editor_property("default_value", default)
    return node


def vector2(material, name, default, x, y):
    node = expression(material, unreal.MaterialExpressionVectorParameter, x, y)
    node.set_editor_property("parameter_name", name)
    node.set_editor_property("default_value", unreal.LinearColor(default[0], default[1], 0.0, 0.0))
    mask = expression(material, unreal.MaterialExpressionComponentMask, x + 200, y)
    mask.set_editor_property("r", True)
    mask.set_editor_property("g", True)
    mask.set_editor_property("b", False)
    mask.set_editor_property("a", False)
    MEL.connect_material_expressions(node, "", mask, "")
    return mask


def custom(material, code, inputs, output_type, x, y):
    node = expression(material, unreal.MaterialExpressionCustom, x, y)
    node.set_editor_property("code", code)
    node.set_editor_property("output_type", output_type)
    pins = []
    for name in inputs:
        pin = unreal.CustomInput()
        pin.set_editor_property("input_name", name)
        pins.append(pin)
    node.set_editor_property("inputs", pins)
    return node


def collection_param(material, mpc, name, x, y):
    node = expression(material, unreal.MaterialExpressionCollectionParameter, x, y)
    node.set_editor_property("collection", mpc)
    node.set_editor_property("parameter_name", name)
    return node


FRONT_CODE = """return lerp(1.0, PD <= CD.x + 1.0 ? 1.0 : 0.0, F);"""


def front_mask(material, x, y):
    """FrontOnly 1 (the cg_drawGun 3 weapon): only the surface nearest to the eye, by the custom depth that an
    invisible copy of the weapon writes - the back sides and parts behind do not shine through."""
    node = custom(material, FRONT_CODE, ["PD", "CD", "F"], unreal.CustomMaterialOutputType.CMOT_FLOAT1, x, y)
    MEL.connect_material_expressions(expression(material, unreal.MaterialExpressionPixelDepth, x - 300, y - 60), "", node, "PD")
    scene = expression(material, unreal.MaterialExpressionSceneTexture, x - 300, y + 20)
    scene.set_editor_property("scene_texture_id", unreal.SceneTextureId.PPI_CUSTOM_DEPTH)
    MEL.connect_material_expressions(scene, "Color", node, "CD")
    MEL.connect_material_expressions(scalar(material, "FrontOnly", 0.0, x - 300, y + 120), "", node, "F")
    return node


SOFT_CODE = """return F > 0.0 ? saturate((SD - PD) / F) : 1.0;"""


def soft_mask(material, x, y):
    """SoftDepth > 0 (explosion sprites): fades out where the sprite dips into walls and floors (cm), instead of a
    hard straight cut line."""
    node = custom(material, SOFT_CODE, ["SD", "PD", "F"], unreal.CustomMaterialOutputType.CMOT_FLOAT1, x, y)
    MEL.connect_material_expressions(expression(material, unreal.MaterialExpressionSceneDepth, x - 300, y - 60), "", node, "SD")
    MEL.connect_material_expressions(expression(material, unreal.MaterialExpressionPixelDepth, x - 300, y + 20), "", node, "PD")
    MEL.connect_material_expressions(scalar(material, "SoftDepth", 0.0, x - 300, y + 120), "", node, "F")
    return node


FOG_CODE = """float3 v = WP - Cam;
float inside = 1.0;
if (dot(PN, PN) > 0.5)
{
    float sp = dot(PN, WP) - PD;
    float se = dot(PN, Cam) - PD;
    if (sp > 0.0 && se > 0.0) inside = 0.0;
    else if (sp > 0.0 || se > 0.0) inside = -min(sp, se) / max(abs(sp - se), 0.001);
}
return On * saturate(length(v) * inside / max(Dist, 1.0));"""


def fog_amount(material, x, y):
    """How much a Quake fog volume (fogparms) covers the pixel: the length of the view ray inside the fog over the
    fog's distance to opaque. Returns (amount node, FogColor parameter)."""
    node = custom(material, FOG_CODE, ["WP", "Cam", "PN", "PD", "On", "Dist"], unreal.CustomMaterialOutputType.CMOT_FLOAT1, x, y)
    MEL.connect_material_expressions(expression(material, unreal.MaterialExpressionWorldPosition, x - 300, y - 120), "", node, "WP")
    MEL.connect_material_expressions(expression(material, unreal.MaterialExpressionCameraPositionWS, x - 300, y - 60), "", node, "Cam")
    plane = expression(material, unreal.MaterialExpressionVectorParameter, x - 300, y)
    plane.set_editor_property("parameter_name", "FogPlane")
    plane.set_editor_property("default_value", unreal.LinearColor(0.0, 0.0, 0.0, 0.0))
    MEL.connect_material_expressions(plane, "RGB", node, "PN")
    MEL.connect_material_expressions(plane, "A", node, "PD")
    color = expression(material, unreal.MaterialExpressionVectorParameter, x - 300, y + 150)
    color.set_editor_property("parameter_name", "FogColor")
    color.set_editor_property("default_value", unreal.LinearColor(0.0, 0.0, 0.0, 0.0))
    MEL.connect_material_expressions(color, "A", node, "On")
    MEL.connect_material_expressions(scalar(material, "FogDistance", 1.0, x - 300, y + 300), "", node, "Dist")
    return node, color


def fogged(material, final, mode, x, y):
    """The color with the fog over it: opaque / translucent layers fade to the fog color, additive glow fades out,
    a filter (modulate) layer fades to no change."""
    amount, color = fog_amount(material, x - 300, y)
    mix = expression(material, unreal.MaterialExpressionLinearInterpolate, x, y)
    MEL.connect_material_expressions(final, "", mix, "A")
    if mode == "add":
        mix.set_editor_property("const_b", 0.0)
    elif mode == "modulate":
        mix.set_editor_property("const_b", 1.0)
    else:
        MEL.connect_material_expressions(color, "RGB", mix, "B")
    MEL.connect_material_expressions(amount, "", mix, "Alpha")
    return mix, amount


def make_material(name, blend, two_sided, opacity, mpc=None):
    path = "/Game/QL/" + name
    if LIB.does_asset_exist(path):
        LIB.delete_asset(path)
    material = ASSETS.create_asset(name, "/Game/QL", unreal.Material, unreal.MaterialFactoryNew())
    material.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    material.set_editor_property("blend_mode", blend)
    material.set_editor_property("two_sided", two_sided)

    # shader time: world time minus TimeOffset (effects start their animation at 0 when they appear)
    world_time = expression(material, unreal.MaterialExpressionTime, -2400, 400)
    time = expression(material, unreal.MaterialExpressionSubtract, -2200, 400)
    MEL.connect_material_expressions(world_time, "", time, "A")
    MEL.connect_material_expressions(scalar(material, "TimeOffset", 0.0, -2400, 500), "", time, "B")

    # texture coordinates: scale, scroll, rotate, or a reflection (tcGen environment)
    uv0 = expression(material, unreal.MaterialExpressionTextureCoordinate, -2200, -400)
    camera = expression(material, unreal.MaterialExpressionCameraVectorWS, -2200, 600)
    normal = expression(material, unreal.MaterialExpressionVertexNormalWS, -2200, 700)
    uv = custom(material, UV_CODE, ["UV", "Scale", "Scroll", "Rot", "T", "CamVec", "N", "EnvMix"],
                unreal.CustomMaterialOutputType.CMOT_FLOAT2, -1500, -300)
    MEL.connect_material_expressions(uv0, "", uv, "UV")
    MEL.connect_material_expressions(vector2(material, "TcScale", (1.0, 1.0), -2000, -250), "", uv, "Scale")
    MEL.connect_material_expressions(vector2(material, "TcScroll", (0.0, 0.0), -2000, -100), "", uv, "Scroll")
    MEL.connect_material_expressions(scalar(material, "TcRotate", 0.0, -2000, 50), "", uv, "Rot")
    MEL.connect_material_expressions(time, "", uv, "T")
    MEL.connect_material_expressions(camera, "", uv, "CamVec")
    MEL.connect_material_expressions(normal, "", uv, "N")
    MEL.connect_material_expressions(scalar(material, "EnvMix", 0.0, -2000, 150), "", uv, "EnvMix")

    base = expression(material, unreal.MaterialExpressionTextureSampleParameter2D, -1100, -300)
    base.set_editor_property("parameter_name", "Base")
    base.set_editor_property("texture", WHITE)
    MEL.connect_material_expressions(uv, "", base, "UVs")

    uv1 = expression(material, unreal.MaterialExpressionTextureCoordinate, -1400, 100)
    uv1.set_editor_property("coordinate_index", 1)
    lightmap = expression(material, unreal.MaterialExpressionTextureSampleParameter2D, -1100, 100)
    lightmap.set_editor_property("parameter_name", "Lightmap")
    lightmap.set_editor_property("texture", WHITE)
    MEL.connect_material_expressions(uv1, "", lightmap, "UVs")

    # rgbGen wave
    wave = custom(material, WAVE_CODE, ["WaveBase", "WaveAmp", "WavePhase", "WaveFreq", "T", "Form"],
                  unreal.CustomMaterialOutputType.CMOT_FLOAT1, -1100, 500)
    MEL.connect_material_expressions(scalar(material, "WaveBase", 1.0, -1400, 450), "", wave, "WaveBase")
    MEL.connect_material_expressions(scalar(material, "WaveAmp", 0.0, -1400, 550), "", wave, "WaveAmp")
    MEL.connect_material_expressions(scalar(material, "WavePhase", 0.0, -1400, 650), "", wave, "WavePhase")
    MEL.connect_material_expressions(scalar(material, "WaveFreq", 0.0, -1400, 750), "", wave, "WaveFreq")
    MEL.connect_material_expressions(time, "", wave, "T")
    MEL.connect_material_expressions(scalar(material, "WaveForm", 0.0, -1400, 850), "", wave, "Form")

    color = expression(material, unreal.MaterialExpressionVertexColor, -1100, 300)
    brightness = scalar(material, "Brightness", 1.0, -700, 600)

    lit = multiply(material, base, "RGB", lightmap, "RGB", -700, 0)
    tinted = multiply(material, lit, "", color, "", -500, 100)
    pulsed = multiply(material, tinted, "", wave, "", -350, 200)
    tint = expression(material, unreal.MaterialExpressionVectorParameter, -700, 800)
    tint.set_editor_property("parameter_name", "Tint")
    tint.set_editor_property("default_value", unreal.LinearColor(1.0, 1.0, 1.0, 1.0))
    bright = multiply(material, pulsed, "", brightness, "", -200, 300)
    final = multiply(material, bright, "", tint, "RGB", -100, 400)
    if opacity == "premultiply":
        # additive: Quake Live's PNGs keep color in their transparent parts, only the alpha shape may glow
        final = multiply(material, final, "", base, "A", -50, 450)
        final = multiply(material, final, "", front_mask(material, -300, 1500), "", 0, 500)
        final = multiply(material, final, "", soft_mask(material, -300, 1800), "", 50, 550)
    if mpc is not None:
        # dynamic lights: the texture lit by the nearest lights (added to the lightmapped color, like Quake's dlights)
        names = ["WP", "N", "On"] + ["P%d" % i for i in range(8)] + ["C%d" % i for i in range(8)]
        light = custom(material, DLIGHT_CODE, names, unreal.CustomMaterialOutputType.CMOT_FLOAT3, -700, 1100)
        MEL.connect_material_expressions(expression(material, unreal.MaterialExpressionWorldPosition, -1100, 1000), "", light, "WP")
        MEL.connect_material_expressions(normal, "", light, "N")
        MEL.connect_material_expressions(collection_param(material, mpc, "DLOn", -1100, 1100), "", light, "On")
        for i in range(8):
            MEL.connect_material_expressions(collection_param(material, mpc, "DL%d" % i, -1100, 1200 + i * 60), "", light, "P%d" % i)
            MEL.connect_material_expressions(collection_param(material, mpc, "DC%d" % i, -1100, 1700 + i * 60), "", light, "C%d" % i)
        texel = multiply(material, base, "RGB", color, "RGB", -500, 1000)
        lit_texel = multiply(material, texel, "", light, "", -350, 1050)
        lit_bright = multiply(material, lit_texel, "", brightness, "", -250, 1100)
        total = expression(material, unreal.MaterialExpressionAdd, -50, 700)
        MEL.connect_material_expressions(final, "", total, "A")
        MEL.connect_material_expressions(lit_bright, "", total, "B")
        final = total
    fog_mode = "add" if opacity == "premultiply" else ("modulate" if blend == unreal.BlendMode.BLEND_MODULATE else "color")
    final, _ = fogged(material, final, fog_mode, 150, 800)
    MEL.connect_material_property(final, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

    if opacity == "mask":
        MEL.connect_material_property(base, "A", unreal.MaterialProperty.MP_OPACITY_MASK)
        material.set_editor_property("opacity_mask_clip_value", 0.5)
    elif opacity == "alpha":
        alpha = multiply(material, base, "A", color, "A", -400, 500)
        faded = multiply(material, alpha, "", tint, "A", -250, 550)
        faded = multiply(material, faded, "", front_mask(material, -500, 1500), "", -150, 600)
        faded = multiply(material, faded, "", soft_mask(material, -500, 1800), "", -100, 650)
        MEL.connect_material_property(faded, "", unreal.MaterialProperty.MP_OPACITY)

    MEL.recompile_material(material)
    LIB.save_asset(path)
    unreal.log("Saved " + path)


HD_CODE = """float3 n = normalize(NormalTex * 2.0 - 1.0);
float cavity = lerp(1.0, saturate(n.z * n.z * 1.15), Relief);
return cavity;"""


def texture_param(material, name, x, y, uv, linear):
    node = expression(material, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    node.set_editor_property("parameter_name", name)
    node.set_editor_property("texture", WHITE)
    # linear data (normal, RMA): the game creates those textures without sRGB, so a color sampler reads them raw
    # (a linear sampler would need a linear placeholder texture)
    MEL.connect_material_expressions(uv, "", node, "UVs")
    return node


def make_hd_material(name, masked, mpc):
    path = "/Game/QL/" + name
    if LIB.does_asset_exist(path):
        LIB.delete_asset(path)
    material = ASSETS.create_asset(name, "/Game/QL", unreal.Material, unreal.MaterialFactoryNew())
    material.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    material.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED if masked else unreal.BlendMode.BLEND_OPAQUE)
    material.set_editor_property("two_sided", masked)

    uv0 = expression(material, unreal.MaterialExpressionTextureCoordinate, -2000, -400)
    uv = multiply(material, uv0, "", vector2(material, "TcScale", (1.0, 1.0), -2200, -250), "", -1700, -350)
    base = texture_param(material, "Base", -1300, -500, uv, False)
    normal_tex = texture_param(material, "NormalTex", -1300, -200, uv, True)
    rma = texture_param(material, "RMA", -1300, 100, uv, True)
    uv1 = expression(material, unreal.MaterialExpressionTextureCoordinate, -1600, 400)
    uv1.set_editor_property("coordinate_index", 1)
    lightmap = texture_param(material, "Lightmap", -1300, 400, uv1, False)
    color = expression(material, unreal.MaterialExpressionVertexColor, -1300, 700)
    tint = expression(material, unreal.MaterialExpressionVectorParameter, -1300, 850)
    tint.set_editor_property("parameter_name", "Tint")
    tint.set_editor_property("default_value", unreal.LinearColor(1.0, 1.0, 1.0, 1.0))

    # the tangent-space normal (stored 0..1) for the lighting, its cavities for the baked light
    unpack = custom(material, "return normalize(NormalTex * 2.0 - 1.0);", ["NormalTex"], unreal.CustomMaterialOutputType.CMOT_FLOAT3, -900, -200)
    MEL.connect_material_expressions(normal_tex, "RGB", unpack, "NormalTex")
    cavity = custom(material, HD_CODE, ["NormalTex", "Relief"], unreal.CustomMaterialOutputType.CMOT_FLOAT1, -900, 0)
    MEL.connect_material_expressions(normal_tex, "RGB", cavity, "NormalTex")
    MEL.connect_material_expressions(scalar(material, "Relief", 1.0, -1100, 50), "", cavity, "Relief")

    tinted = multiply(material, base, "RGB", tint, "RGB", -800, -500)
    baked = multiply(material, tinted, "", lightmap, "RGB", -600, -100)
    baked_vc = multiply(material, baked, "", color, "RGB", -450, 0)
    baked_ao = multiply(material, baked_vc, "", rma, "B", -300, 100)
    baked_cav = multiply(material, baked_ao, "", cavity, "", -150, 200)
    emissive = multiply(material, baked_cav, "", scalar(material, "Brightness", 1.0, -300, 300), "", 0, 250)
    if mpc is not None:
        names = ["WP", "N", "On"] + ["P%d" % i for i in range(8)] + ["C%d" % i for i in range(8)]
        light = custom(material, DLIGHT_CODE, names, unreal.CustomMaterialOutputType.CMOT_FLOAT3, -600, 1100)
        vnormal = expression(material, unreal.MaterialExpressionVertexNormalWS, -1000, 1000)
        MEL.connect_material_expressions(expression(material, unreal.MaterialExpressionWorldPosition, -1000, 950), "", light, "WP")
        MEL.connect_material_expressions(vnormal, "", light, "N")
        MEL.connect_material_expressions(collection_param(material, mpc, "DLOn", -1000, 1100), "", light, "On")
        for i in range(8):
            MEL.connect_material_expressions(collection_param(material, mpc, "DL%d" % i, -1000, 1200 + i * 60), "", light, "P%d" % i)
            MEL.connect_material_expressions(collection_param(material, mpc, "DC%d" % i, -1000, 1700 + i * 60), "", light, "C%d" % i)
        dl = multiply(material, tinted, "", light, "", -300, 1050)
        dl_cav = multiply(material, dl, "", cavity, "", -150, 1100)
        total = expression(material, unreal.MaterialExpressionAdd, 150, 400)
        MEL.connect_material_expressions(emissive, "", total, "A")
        MEL.connect_material_expressions(dl_cav, "", total, "B")
        emissive = total
    # fog: the baked light fades to the fog color, the scene lights' share with it
    emissive, amount = fogged(material, emissive, "color", 400, 400)
    MEL.connect_material_property(emissive, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    diffuse = multiply(material, tinted, "", scalar(material, "HDDiffuse", 0.25, -600, -650), "", -300, -600)
    clear = expression(material, unreal.MaterialExpressionOneMinus, -150, -700)
    MEL.connect_material_expressions(amount, "", clear, "")
    diffuse = multiply(material, diffuse, "", clear, "", -50, -650)
    MEL.connect_material_property(diffuse, "", unreal.MaterialProperty.MP_BASE_COLOR)
    MEL.connect_material_property(unpack, "", unreal.MaterialProperty.MP_NORMAL)
    rough = multiply(material, rma, "R", scalar(material, "RoughScale", 1.0, -900, 250), "", -600, 250)
    MEL.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    MEL.connect_material_property(rma, "G", unreal.MaterialProperty.MP_METALLIC)
    if masked:
        MEL.connect_material_property(base, "A", unreal.MaterialProperty.MP_OPACITY_MASK)
        material.set_editor_property("opacity_mask_clip_value", 0.5)
    MEL.recompile_material(material)
    LIB.save_asset(path)
    unreal.log("Saved " + path)


LIGHTS = make_light_collection()
make_hd_material("M_Q3HD", False, LIGHTS)
make_hd_material("M_Q3HDMasked", True, LIGHTS)
make_material("M_Q3Opaque", unreal.BlendMode.BLEND_OPAQUE, False, None, LIGHTS)
make_material("M_Q3Masked", unreal.BlendMode.BLEND_MASKED, True, "mask", LIGHTS)
make_material("M_Q3Translucent", unreal.BlendMode.BLEND_TRANSLUCENT, True, "alpha")
make_material("M_Q3Additive", unreal.BlendMode.BLEND_ADDITIVE, True, "premultiply")
make_material("M_Q3Modulate", unreal.BlendMode.BLEND_MODULATE, True, None)

LEVEL_PATH = "/Game/Maps/Q3Map"
if not LIB.does_asset_exist(LEVEL_PATH):
    world = unreal.EditorLoadingAndSavingUtils.new_blank_map(False)
    actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    actors.spawn_actor_from_class(unreal.load_class(None, "/Script/bfa2.QLBspMap"), unreal.Vector(0.0, 0.0, 0.0), unreal.Rotator(0.0, 0.0, 0.0))
    if unreal.EditorLoadingAndSavingUtils.save_map(world, LEVEL_PATH):
        unreal.log("Saved " + LEVEL_PATH)
    else:
        unreal.log_error("Could not save " + LEVEL_PATH)
