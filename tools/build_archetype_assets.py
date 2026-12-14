"""Build Layer 2 archetype common assets and pure-engine AnimationClip / Avatar UnityFS6 bundles.

Generates:
  1. Archetype defaults JSON (`girl-defaults.json`) — LookAtIK, CapsuleOcclusion, EmoEyeCtrl,
     6 standard AvatarMask path lists, and default common expression clip names.
  2. Pure-engine Generic Avatar UnityFS6 bundle (`girl-avatar.bundle`, ClassID 90) from clean
     core humanoid + facial rig skeleton rest poses (zero external CABs, zero MonoBehaviours,
     zero character-specific bones).
  3. Pure-engine AnimationClip UnityFS6 bundles (`girl-expressions.bundle`, character
     `expressions/clips.bundle`, `actions/clips.bundle`, ClassID 74) using exact HSR
     2019.4.34f1\\n2 m_DenseClip binary layout (enable_type_tree = False, zero external CABs,
     zero MonoBehaviours).
"""
from __future__ import annotations

import argparse
import copy
import hashlib
import importlib
import json
import struct
import zlib
from pathlib import Path

from UnityPy.enums import BuildTarget, ClassIDType
from UnityPy.files import BundleFile, SerializedFile
from UnityPy.files.BundleFile import ArchiveFlagsOld
from UnityPy.files.File import File
from UnityPy.files.ObjectReader import ObjectReader
from UnityPy.helpers import TypeTreeHelper
from UnityPy.helpers.Tpk import get_typetree_node
from UnityPy.helpers.UnityVersion import UnityVersion
from UnityPy.streams import EndianBinaryReader, EndianBinaryWriter

SERIALIZED = importlib.import_module("UnityPy.files.SerializedFile")

_ORIG_UV_FROM_STR = UnityVersion.from_str
UnityVersion.from_str = classmethod(lambda cls, v: _ORIG_UV_FROM_STR(v.splitlines()[0]))

BUNDLE_ENGINE_VERSION = "2019.4.34f1"
SERIALIZED_UNITY_VERSION = "2019.4.34f1\n2"

ENGINE_TYPE_HASHES = {
    74: bytes.fromhex("ac7aca4d7af2d1c1a4498e0fc82da456"),   # AnimationClip (HSR ACL/int16 layout)
    142: bytes.fromhex("97da5f4688e45a57c8b42d4f42497297"),  # AssetBundle
}


def crc32_path(text: str) -> int:
    if not text:
        return 0
    return zlib.crc32(text.encode("utf-8")) & 0xFFFFFFFF


def _defaults(node):
    if node.m_Type == "string":
        return ""
    if node.m_Type == "TypelessData":
        return b""
    if node.m_Type == "bool":
        return False
    if node.m_Type in TypeTreeHelper.FUNCTION_WRITE_MAP:
        return 0
    if node.m_Type == "pair":
        return tuple(_defaults(c) for c in node.m_Children)
    if node.m_Children and node.m_Children[0].m_Type == "Array":
        return []
    return {c.m_Name: _defaults(c) for c in node.m_Children}


def _identity_xform() -> dict:
    return {
        "t": {"x": 0.0, "y": 0.0, "z": 0.0},
        "q": {"x": 0.0, "y": 0.0, "z": 0.0, "w": 1.0},
        "s": {"x": 1.0, "y": 1.0, "z": 1.0},
    }


def _empty_human_pose() -> dict:
    goal = {
        "m_X": _identity_xform(),
        "m_WeightT": 0.0,
        "m_WeightR": 0.0,
        "m_HintT": {"x": 0.0, "y": 0.0, "z": 0.0},
        "m_HintWeightT": 0.0,
    }
    hand = {
        "m_GrabX": _identity_xform(),
        "m_DoFArray": [0.0] * 20,
        "m_Override": 0.0,
        "m_CloseOpen": 0.0,
        "m_InOut": 0.0,
        "m_Grab": 0.0,
    }
    return {
        "m_RootX": _identity_xform(),
        "m_LookAtPosition": {"x": 0.0, "y": 0.0, "z": 0.0},
        "m_LookAtWeight": {"x": 0.0, "y": 0.0, "z": 0.0, "w": 0.0},
        "m_GoalArray": [copy.deepcopy(goal) for _ in range(4)],
        "m_LeftHandPose": copy.deepcopy(hand),
        "m_RightHandPose": copy.deepcopy(hand),
        "m_DoFArray": [0.0] * 55,
        "m_TDoFArray": [{"x": 0.0, "y": 0.0, "z": 0.0} for _ in range(21)],
    }


def _prepare_blob_node(root):
    idx = 0
    for n in root.traverse():
        if getattr(n, "m_Index", None) is None:
            n.m_Index = idx
        if getattr(n, "m_TypeFlags", None) is None:
            n.m_TypeFlags = 1 if n.m_Type == "Array" else 0
        if getattr(n, "m_MetaFlag", None) is None:
            n.m_MetaFlag = 0
        if getattr(n, "m_RefTypeHash", None) is None:
            n.m_RefTypeHash = 0
        idx += 1
    return root


def _make_serialized_type(class_id: int, old_type_hash: bytes | None, node=None):
    st = object.__new__(SERIALIZED.SerializedType)
    st.class_id = class_id
    st.is_stripped_type = False
    st.script_type_index = -1
    st.node = _prepare_blob_node(node) if node is not None else None
    st.script_id = None
    st.old_type_hash = old_type_hash if old_type_hash is not None else b"\x00" * 16
    st.type_dependencies = ()
    st.m_ClassName = None
    st.m_NameSpace = None
    st.m_AssemblyName = None
    return st


def _new_bundle_and_asset(bundle_name: str, cab_name: str, enable_type_tree: bool = False):
    bundle = object.__new__(BundleFile)
    File.__init__(bundle, name=bundle_name)
    bundle.signature = "UnityFS"
    bundle.version = 6
    bundle.version_player = "5.x.x"
    bundle.version_engine = BUNDLE_ENGINE_VERSION
    bundle.dataflags = ArchiveFlagsOld(64)
    bundle._block_info_flags = 64
    bundle._uses_block_alignment = False

    asset = object.__new__(SerializedFile)
    File.__init__(asset, parent=bundle, name=cab_name)
    header = object.__new__(SERIALIZED.SerializedFileHeader)
    header.metadata_size = header.file_size = header.data_offset = 0
    header.version = 21
    header.endian = "<"
    header.reserved = b"\0" * 3
    asset.header = header
    asset.reader = EndianBinaryReader(b"", endian="<")
    asset.set_version(SERIALIZED_UNITY_VERSION)
    asset.target_platform = BuildTarget.StandaloneWindows64
    asset._m_target_platform = int(BuildTarget.StandaloneWindows64)
    asset._enable_type_tree = enable_type_tree
    asset.types, asset.script_types, asset.externals = [], [], []
    asset.ref_types, asset.objects, asset._cache = [], {}, {}
    asset.big_id_enabled, asset.unknown = 0, 0
    asset.userInformation = ""
    asset.flags = 4
    return bundle, asset


def _add_typetree_object(asset, path_id: int, type_id: int, values: dict, node):
    st = asset.types[type_id]
    obj = ObjectReader(
        asset, asset.reader, path_id, type_id, st, st.class_id,
        ClassIDType(st.class_id), 0, 0, None, None,
    )
    asset.objects[path_id] = obj
    obj.save_typetree(values, nodes=node)
    return obj


def _add_raw_object(asset, path_id: int, type_id: int, raw: bytes):
    st = asset.types[type_id]
    obj = ObjectReader(
        asset, asset.reader, path_id, type_id, st, st.class_id,
        ClassIDType(st.class_id), 0, 0, None, None,
    )
    asset.objects[path_id] = obj
    obj.set_raw_data(raw)
    return obj


def _measure_typetree(value: dict, node) -> int:
    writer = EndianBinaryWriter(endian="<")
    TypeTreeHelper.write_typetree(value, node, writer)
    return len(writer.bytes)


def _pptr(path_id: int) -> dict:
    return {"m_FileID": 0, "m_PathID": path_id}


def serialize_hsr_dense_clip(
    clip_node,
    clip_name: str,
    sample_rate: float,
    stop_time: float,
    looping: bool,
    bindings: list[tuple[str, int]],
    frames: list[list[float]],
    has_root_motion: bool = False,
    reference_pose: list[float] | None = None,
) -> bytes:
    """Serialize a real HSR 2019.4.34f1\\n2 AnimationClip using m_DenseClip.

    bindings: ordered list of (relative_bone_path, attribute) where:
      attribute 1 = localPosition (3 floats)
      attribute 2 = localRotation (4 floats xyzw)
      attribute 3 = localScale    (3 floats)
    frames: list of frame rows, each row having exact total curve float count.
    reference_pose: optional additive reference pose row (same length as a frame row).
      Required for clips evaluated on Unity additive AnimationLayerMixerPlayable layers
      (e.g. MonoEmoPlayableGraph Brow/Eye/Mouth/Blink clips), where Unity computes
      delta = clip(t) - m_ValueArrayReferencePose.
    """
    # Canonicalize binding order to Unity's required grouping:
    # all attr=1 (Position) first, then attr=2 (Rotation), then attr=3 (Scale), then others.
    col_slices: list[tuple[int, int, str, int]] = []
    col_pos = 0
    for path, attr in bindings:
        width = 4 if int(attr) == 2 else 3
        col_slices.append((col_pos, width, path, int(attr)))
        col_pos += width
    curve_count = col_pos
    frame_count = len(frames)
    if curve_count > 0:
        assert frame_count >= 2, f"Clip {clip_name} needs at least 2 frames"
        for row in frames:
            assert len(row) == curve_count, f"Clip {clip_name} row len {len(row)} != {curve_count}"
        if reference_pose is not None:
            assert len(reference_pose) == curve_count, (
                f"Clip {clip_name} reference_pose len {len(reference_pose)} != {curve_count}"
            )
        ordered_slices = sorted(col_slices, key=lambda item: item[3])
        if ordered_slices != col_slices:
            bindings = [(p, a) for _, _, p, a in ordered_slices]
            reordered_frames: list[list[float]] = []
            for row in frames:
                new_row: list[float] = []
                for start, width, _, _ in ordered_slices:
                    new_row.extend(row[start : start + width])
                reordered_frames.append(new_row)
            frames = reordered_frames
            if reference_pose is not None:
                reordered_ref: list[float] = []
                for start, width, _, _ in ordered_slices:
                    reordered_ref.extend(reference_pose[start : start + width])
                reference_pose = reordered_ref
    else:
        frame_count = 0

    w = EndianBinaryWriter(endian="<")
    w.write_aligned_string(clip_name)
    w.write_boolean(False)  # m_Legacy
    w.write_boolean(False)  # m_Compressed
    w.write_boolean(True)   # m_UseHighQualityCurve
    w.align_stream()
    for _ in range(7):  # 7 empty legacy curve vectors
        w.write_int(0)
    w.write_float(float(sample_rate))
    w.write_int(0)  # m_WrapMode
    w.write_bytes(struct.pack("<6f", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0))  # m_Bounds

    mc_w = EndianBinaryWriter(endian="<")
    mc_node = next(c for c in clip_node.m_Children if c.m_Name == "m_MuscleClip")
    dp_node = next(c for c in mc_node.m_Children if c.m_Name == "m_DeltaPose")
    xf_node = next(c for c in mc_node.m_Children if c.m_Name == "m_StartX")

    TypeTreeHelper.write_typetree(_empty_human_pose(), dp_node, mc_w)
    for _ in range(4):
        TypeTreeHelper.write_typetree(_identity_xform(), xf_node, mc_w)
    mc_w.write_bytes(struct.pack("<3f", 0.0, 0.0, 0.0))  # m_AverageSpeed

    # m_StreamedClip: empty (+inf, 0), curveCount=0
    mc_w.write_bytes(struct.pack("<IIII", 2, 0x7F800000, 0, 0))
    # m_DenseClip
    flat_samples: list[float] = []
    for row in frames:
        flat_samples.extend(row)
    mc_w.write_bytes(struct.pack("<IIffI", frame_count, curve_count, float(sample_rate), 0.0, len(flat_samples)))
    if flat_samples:
        mc_w.write_bytes(struct.pack(f"<{len(flat_samples)}f", *flat_samples))
    # HSR m_ACLClip (empty): data=[], curveCount=0, type=0
    mc_w.write_bytes(struct.pack("<III", 0, 0, 0))
    # m_ConstantClip: data=[]
    mc_w.write_int(0)

    # Timing scalars: m_StartTime, m_StopTime, m_OrientationOffsetY, m_Level, m_CycleOffset, m_AverageAngularSpeed
    mc_w.write_bytes(struct.pack("<6f", 0.0, float(stop_time), 0.0, 0.0, 0.0, 0.0))
    # HSR m_IndexArray: 200 x int16(-1)
    mc_w.write_int(200)
    mc_w.write_bytes(struct.pack("<200h", *([-1] * 200)))

    # m_ValueArrayDelta: curve_count * (start, stop)
    mc_w.write_int(curve_count)
    if curve_count > 0:
        first_row = frames[0]
        last_row = frames[-1]
        for a, b in zip(first_row, last_row):
            mc_w.write_bytes(struct.pack("<2f", float(a), float(b)))
    # m_ValueArrayReferencePose: curve_count floats (additive reference pose, or frame 0 for non-additive clips)
    mc_w.write_int(curve_count)
    if curve_count > 0:
        ref_row = reference_pose if reference_pose is not None else frames[0]
        mc_w.write_bytes(struct.pack(f"<{curve_count}f", *(float(x) for x in ref_row)))

    bools = [
        False,    # m_Mirror
        looping,  # m_LoopTime
        False,    # m_LoopBlend
        False,    # m_LoopBlendOrientation
        False,    # m_LoopBlendPositionY
        False,    # m_LoopBlendPositionXZ
        False,    # m_StartAtOrigin
        True,     # m_KeepOriginalOrientation
        True,     # m_KeepOriginalPositionY
        True,     # m_KeepOriginalPositionXZ
        False,    # m_HeightFromFeet
    ]
    for b in bools:
        mc_w.write_boolean(b)
    mc_w.align_stream()
    # HSR extra 16 bytes at end of ClipMuscleConstant
    mc_w.write_bytes(struct.pack("<IIff", 0, 0, float("inf"), float("-inf")))

    mc_bytes = mc_w.bytes
    blob_size = max(2560, ((len(mc_bytes) * 2 + 4096 + 15) & ~15))
    w.write_u_int(blob_size)
    w.write_bytes(mc_bytes)

    # m_ClipBindingConstant: genericBindings
    w.write_int(len(bindings))
    for path, attr in bindings:
        # GenericBinding: path(u32), attribute(u32), script(i32 fileID, i64 pathID), typeID(i32), customType(u8), isPPtrCurve(u8), pad(2)
        w.write_bytes(struct.pack("<IIiqIBBxx", crc32_path(path), int(attr), 0, 0, 4, 0, 0))
    # pptrCurveMapping = []
    w.write_int(0)
    # m_HasGenericRootTransform, m_HasMotionFloatCurves + 2 pad
    w.write_boolean(has_root_motion)
    w.write_boolean(False)
    w.align_stream()
    # m_Events = []
    w.write_int(0)
    # HSR extra trailing uint32
    w.write_u_int(0)
    return w.bytes


def build_clip_bundle(
    output_path: Path,
    bundle_name: str,
    cab_name: str,
    clips: list[dict],
) -> dict:
    """Build a pure AnimationClip-only UnityFS6 bundle (zero MonoBehaviours, zero external CABs)."""
    uv = UnityVersion.from_str(BUNDLE_ENGINE_VERSION)
    node_ab = get_typetree_node(142, uv)
    node_clip = get_typetree_node(74, uv)

    bundle, asset = _new_bundle_and_asset(bundle_name, cab_name, enable_type_tree=False)
    tid_ab = len(asset.types)
    asset.types.append(_make_serialized_type(142, ENGINE_TYPE_HASHES[142]))
    tid_clip = len(asset.types)
    asset.types.append(_make_serialized_type(74, ENGINE_TYPE_HASHES[74]))

    preload = []
    container = []
    pid = 10
    for c in clips:
        raw = serialize_hsr_dense_clip(
            node_clip,
            clip_name=c["name"],
            sample_rate=c.get("sample_rate", 30.0),
            stop_time=c.get("stop_time", 1.0 / 30.0),
            looping=bool(c.get("looping", False)),
            bindings=[(b["path"], int(b["attr"])) for b in c["bindings"]],
            frames=c["frames"],
            has_root_motion=bool(c.get("has_root_motion", False)),
            reference_pose=c.get("reference_pose"),
        )
        _add_raw_object(asset, pid, tid_clip, raw)
        idx = len(preload)
        preload.append(_pptr(pid))
        addr = c.get("address", c["name"]).lower()
        container.append((addr, {"preloadIndex": idx, "preloadSize": 1, "asset": _pptr(pid)}))
        pid += 1

    ab_val = _defaults(node_ab)
    ab_val["m_Name"] = bundle_name
    ab_val["m_AssetBundleName"] = bundle_name
    ab_val["m_PreloadTable"] = preload
    ab_val["m_Container"] = container
    ab_val["m_RuntimeCompatibility"] = 1
    _add_typetree_object(asset, 1, tid_ab, ab_val, node_ab)

    bundle.files[cab_name] = asset
    output_path.parent.mkdir(parents=True, exist_ok=True)
    raw_bundle = bundle.save("none")
    output_path.write_bytes(raw_bundle)
    return {
        "output": str(output_path),
        "bytes": len(raw_bundle),
        "clips": len(clips),
        "sha256_12": hashlib.sha256(raw_bundle).hexdigest()[:12].upper(),
    }


def build_generic_avatar_bundle(
    output_path: Path,
    bundle_name: str,
    cab_name: str,
    avatar_name: str,
    asset_address: str,
    skeleton_nodes: list[dict],
    root_motion_bone_path: str = "Main/Root_M",
) -> dict:
    """Build a pure Generic Avatar UnityFS6 bundle with embedded TypeTree (zero external CABs)."""
    uv = UnityVersion.from_str(BUNDLE_ENGINE_VERSION)
    node_ab = get_typetree_node(142, uv)
    node_av = get_typetree_node(90, uv)

    bundle, asset = _new_bundle_and_asset(bundle_name, cab_name, enable_type_tree=True)
    tid_ab = len(asset.types)
    asset.types.append(_make_serialized_type(142, ENGINE_TYPE_HASHES[142], node=node_ab))
    tid_av = len(asset.types)
    asset.types.append(_make_serialized_type(90, None, node=node_av))

    # Build ordered skeleton array starting with virtual root "" at index 0
    path_to_idx = {"": 0}
    sk_nodes = [{"m_ParentId": -1, "m_AxesId": -1}]
    sk_ids = [0]
    sk_name_ids = [0]
    sk_poses = [_identity_xform()]
    tos = [(0, "")]

    for n in skeleton_nodes:
        path = n["path"]
        if path in path_to_idx:
            continue
        parent_path = path.rsplit("/", 1)[0] if "/" in path else ""
        parent_idx = path_to_idx.get(parent_path, 0)
        idx = len(sk_nodes)
        path_to_idx[path] = idx
        leaf = path.rsplit("/", 1)[-1]
        pid_hash = crc32_path(path)
        lid_hash = crc32_path(leaf)
        sk_nodes.append({"m_ParentId": parent_idx, "m_AxesId": -1})
        sk_ids.append(pid_hash)
        sk_name_ids.append(lid_hash)
        pos = n.get("pos", [0.0, 0.0, 0.0])
        rot = n.get("rot", [0.0, 0.0, 0.0, 1.0])
        scl = n.get("scale", [1.0, 1.0, 1.0])
        sk_poses.append({
            "t": {"x": float(pos[0]), "y": float(pos[1]), "z": float(pos[2])},
            "q": {"x": float(rot[0]), "y": float(rot[1]), "z": float(rot[2]), "w": float(rot[3])},
            "s": {"x": float(scl[0]), "y": float(scl[1]), "z": float(scl[2])},
        })
        tos.append((pid_hash, path))

    # Deduplicate and sort m_TOS by hash (Unity map order)
    tos_map = {}
    for h, s in tos:
        tos_map[h] = s
    tos_sorted = sorted(tos_map.items(), key=lambda kv: kv[0])

    rm_idx = path_to_idx.get(root_motion_bone_path, -1)

    # Build root-motion ancestor chain ("" -> ... -> root_motion_bone_path) so Unity's
    # SkeletonPoseComputeGlobal(m_RootMotionSkeleton, ...) has valid non-empty nodes/poses/indices.
    rm_chain: list[int] = []
    if rm_idx >= 0:
        cur = rm_idx
        while cur >= 0:
            rm_chain.append(cur)
            cur = sk_nodes[cur]["m_ParentId"]
        rm_chain.reverse()

    rm_nodes = [{"m_ParentId": i - 1, "m_AxesId": -1} for i in range(len(rm_chain))]
    rm_ids = [sk_ids[idx] for idx in rm_chain]
    rm_poses = [copy.deepcopy(sk_poses[idx]) for idx in rm_chain]
    rm_bone_x = copy.deepcopy(sk_poses[rm_idx]) if rm_idx >= 0 else _identity_xform()

    av_val = _defaults(node_av)
    av_val["m_Name"] = avatar_name
    av_const = av_val["m_Avatar"]
    av_const["m_AvatarSkeleton"]["data"]["m_Node"] = sk_nodes
    av_const["m_AvatarSkeleton"]["data"]["m_ID"] = sk_ids
    av_const["m_AvatarSkeleton"]["data"]["m_AxesArray"] = []
    av_const["m_AvatarSkeletonPose"]["data"]["m_X"] = sk_poses
    av_const["m_DefaultPose"]["data"]["m_X"] = copy.deepcopy(sk_poses)
    av_const["m_SkeletonNameIDArray"] = sk_name_ids
    av_const["m_Human"]["data"]["m_RootX"] = _identity_xform()
    av_const["m_Human"]["data"]["m_Scale"] = 1.0
    av_const["m_RootMotionBoneIndex"] = rm_idx
    av_const["m_RootMotionBoneX"] = rm_bone_x
    av_const["m_RootMotionSkeleton"]["data"]["m_Node"] = rm_nodes
    av_const["m_RootMotionSkeleton"]["data"]["m_ID"] = rm_ids
    av_const["m_RootMotionSkeleton"]["data"]["m_AxesArray"] = []
    av_const["m_RootMotionSkeletonPose"]["data"]["m_X"] = rm_poses
    av_const["m_RootMotionSkeletonIndexArray"] = list(rm_chain)
    av_val["m_TOS"] = tos_sorted
    hd = av_val["m_HumanDescription"]
    hd["m_GlobalScale"] = 1.0
    hd["m_RootMotionBoneName"] = root_motion_bone_path if rm_idx >= 0 else ""
    hd["m_SkeletonHasParents"] = True

    av_const_node = next(c for c in node_av.m_Children if c.m_Name == "m_Avatar")
    av_ser_len = _measure_typetree(av_const, av_const_node)
    av_val["m_AvatarSize"] = ((av_ser_len * 2 + 4096 + 15) & ~15)

    _add_typetree_object(asset, 2, tid_av, av_val, node_av)

    ab_val = _defaults(node_ab)
    ab_val["m_Name"] = bundle_name
    ab_val["m_AssetBundleName"] = bundle_name
    ab_val["m_PreloadTable"] = [_pptr(2)]
    ab_val["m_Container"] = [
        (asset_address.lower(), {"preloadIndex": 0, "preloadSize": 1, "asset": _pptr(2)})
    ]
    ab_val["m_RuntimeCompatibility"] = 1
    _add_typetree_object(asset, 1, tid_ab, ab_val, node_ab)

    bundle.files[cab_name] = asset
    output_path.parent.mkdir(parents=True, exist_ok=True)
    raw_bundle = bundle.save("none")
    output_path.write_bytes(raw_bundle)
    return {
        "output": str(output_path),
        "bytes": len(raw_bundle),
        "nodes": len(sk_nodes),
        "root_motion_bone": root_motion_bone_path,
        "root_motion_index": rm_idx,
        "sha256_12": hashlib.sha256(raw_bundle).hexdigest()[:12].upper(),
    }


def is_core_girl_bone(path: str) -> bool:
    """Keep only standard Girl humanoid + facial rig bones (zero Klara-specific hair/skirt/ribbon/belt)."""
    if path in ("Body", "Face", "Face_Mask", "Hair"):
        return False
    if not path.startswith("Main"):
        return False
    # Exclude character-specific secondary motion / outfit / hair bones (typically *_JNT or outfit-named)
    excluded_substrings = (
        "Skirt", "Hair", "Riboon", "Ribbon", "Belt", "Coat", "Sleeve", "Collar",
        "Hood", "Pocket", "Button", "Scarf", "Cape", "Cloth", "Hat", "Tail",
        "Wing", "Ornament", "Pendant", "Tassel", "Klara", "Shoe", "Sock",
        "Dress", "Apron", "Bandage", "_JNT",
    )
    parts = path.split("/")
    if "joint_skin_GRP" in parts:
        return True
    for part in parts:
        for tok in excluded_substrings:
            if tok.lower() in part.lower():
                return False
    return True


def build_girl_defaults_and_avatar(probe_path: Path, archetypes_dir: Path, test_clip_out: Path | None = None) -> dict:
    data = json.loads(probe_path.read_text(encoding="utf-8"))
    by_kind: dict[str, list[dict]] = {}
    for ev in data:
        d = ev.get("data")
        if isinstance(d, dict) and "kind" in d:
            by_kind.setdefault(d["kind"], []).append(d)

    skel_nodes_raw = by_kind["phase5-skeleton-ref"][0]["nodes"]
    core_nodes = []
    short_to_path: dict[str, str] = {}
    for n in skel_nodes_raw:
        p = n["path"]
        if is_core_girl_bone(p):
            core_nodes.append({
                "path": p,
                "pos": list(n["pos"]),
                "rot": list(n["rot"]),
                "scale": list(n["scale"]),
            })
            leaf = p.rsplit("/", 1)[-1]
            short_to_path.setdefault(leaf, p)

    # Resolve LookAt
    la_raw = by_kind["phase5-lookat-ref"][0]
    solver = la_raw["solver"]
    constraint = la_raw["constraint"]
    look_at = {
        "fade_in": la_raw["fade_in"],
        "fade_out": la_raw["fade_out"],
        "speed": la_raw["speed"],
        "stop_speed": la_raw["stop_speed"],
        "up_down_filter": la_raw["up_down_filter"],
        "left_right_filter": la_raw["left_right_filter"],
        "head_path": short_to_path[solver["head"]],
        "left_shoulder_path": short_to_path.get("Shoulder_L", ""),
        "right_shoulder_path": short_to_path.get("Shoulder_R", ""),
        "spine_num": solver["spine_num"],
        "body_weight": solver["body_weight"],
        "head_weight": solver["head_weight"],
        "body_rot_max": solver["body_rot_max"],
        "head_rot_max": solver["head_rot_max"],
        "body_pitch_up": solver["body_pitch_up"],
        "body_pitch_down": solver["body_pitch_down"],
        "head_pitch": solver["head_pitch"],
        "body_default_fwd": solver["body_def_fwd"],
        "head_default_fwd": solver["head_def_fwd"],
        "use_new_rot": solver["use_new_rot"],
        "normalize_target": solver["normalize_target"],
        "upright_curve": [
            {
                "time": k["m_Time"],
                "value": k["m_Value"],
                "in_tangent": k["m_InTangent"],
                "out_tangent": k["m_OutTangent"],
            }
            for k in solver.get("upright_curve", [])
        ],
        "pitch_up": constraint["pitch_up"],
        "pitch_down": constraint["pitch_down"],
        "yaw_left": constraint["yaw_left"],
        "yaw_right": constraint["yaw_right"],
    }

    # Resolve CapsuleOcclusion
    cap_raw = by_kind["phase5-capsule-occ-ref"][0]
    capsules = []
    for c in cap_raw["capsules"]:
        capsules.append({
            "bone_path": short_to_path[c["boneTrans"]],
            "center": [c["center"]["x"], c["center"]["y"], c["center"]["z"]],
            "direction": [c["direction"]["x"], c["direction"]["y"], c["direction"]["z"]],
            "length": c["length"],
            "radius": c["radius"],
            "radius_z": c["radiusZ"],
        })
    capsule_occlusion = {
        "scale": cap_raw["scale"],
        "capsules": capsules,
    }

    # Resolve EmoEyeCtrl
    eye_raw = by_kind["phase5-emo-eye-ref"][0]["data"]
    emo_eye = {
        "origin_path": short_to_path[eye_raw["EyeLookAtOrigin"]],
        "left_eye_path": short_to_path[eye_raw["LeftEye"]],
        "right_eye_path": short_to_path[eye_raw["RightEye"]],
        "left_eye_end_path": short_to_path[eye_raw["LeftEyeEnd"]],
        "right_eye_end_path": short_to_path[eye_raw["RightEyeEnd"]],
        "left_eye_end01_path": short_to_path[eye_raw["LeftEyeEnd01"]],
        "right_eye_end01_path": short_to_path[eye_raw["RightEyeEnd01"]],
        "stop_time": eye_raw["EyeLookAtStopTime"],
        "blink_eye_x_rot": eye_raw["BlinkEyeXRot"],
        "use_rot_z": eye_raw["UseRotZ"],
        "axis_x_range": [eye_raw["EyeLookAtAxisXRange"]["x"], eye_raw["EyeLookAtAxisXRange"]["y"]],
        "axis_y_range": [eye_raw["EyeLookAtAxisYRange"]["x"], eye_raw["EyeLookAtAxisYRange"]["y"]],
        "speed": [eye_raw["EyeLookAtSpeed"]["x"], eye_raw["EyeLookAtSpeed"]["y"]],
        "forward_range": [eye_raw["EyeLookAtForwardRange"]["x"], eye_raw["EyeLookAtForwardRange"]["y"]],
    }

    # Resolve Expression Masks & Common Emo_Girl_* clip lists (ZERO specific-character clips!)
    emo_raw = by_kind["phase5-graph-emotion-ref"][0]
    masks_raw = emo_raw["masks"]
    expression_masks = {
        "left_eye": masks_raw["LeftEyeMask"]["active"],
        "right_eye": masks_raw["RightEyeMask"]["active"],
        "eye": masks_raw["EyeMask"]["active"],
        "left_brow": masks_raw["LeftBrowMask"]["active"],
        "right_brow": masks_raw["RightBrowMask"]["active"],
        "mouth": masks_raw["MouthMask"]["active"],
    }
    brow_clips = [c for c in emo_raw["clips"]["BrowClips"] if c.startswith("Emo_Girl_")]
    eye_clips = [c for c in emo_raw["clips"]["EyeClips"] if c.startswith("Emo_Girl_")]
    mouth_clips = [c for c in emo_raw["clips"]["MouthClips"] if c.startswith("Emo_Girl_")]
    # Standard Girl blink clip name in girl-expressions.bundle
    eye_close_default = "Emo_Girl_Eye_02_Blink"
    if eye_close_default not in eye_clips:
        eye_clips.append(eye_close_default)

    defaults_doc = {
        "format": "hksr.archetype-defaults",
        "schema": 1,
        "face_animator_path": short_to_path["joint_skin_GRP"],
        "face_renderer_name": "Face",
        "mask_renderer_name": "Face_Mask",
        "look_at": look_at,
        "capsule_occlusion": capsule_occlusion,
        "emo_eye": emo_eye,
        "expression_masks": expression_masks,
        "expression_defaults": {
            "brow": "Emo_Girl_Brow_02_Default",
            "eye": "Emo_Girl_Eye_02_Default",
            "mouth": "Emo_Girl_Mouth_00_Default",
            "eye_close": eye_close_default,
        },
        "brow_clips": brow_clips,
        "eye_clips": eye_clips,
        "mouth_clips": mouth_clips,
    }

    archetypes_dir.mkdir(parents=True, exist_ok=True)
    defaults_path = archetypes_dir / "girl-defaults.json"
    defaults_text = json.dumps(defaults_doc, indent=2, ensure_ascii=False)
    assert "Klara" not in defaults_text and "Sparkle" not in defaults_text, "Specific character leaked into girl-defaults.json!"
    defaults_path.write_text(defaults_text + "\n", encoding="utf-8")

    # Exclude facial rig children (joint_face/*) from the body Generic Avatar so the body Animator
    # never writes default poses over MonoEmoPlayableGraph-controlled facial transforms.
    avatar_nodes = [n for n in core_nodes if "/joint_face" not in n["path"]]
    avatar_info = build_generic_avatar_bundle(
        output_path=archetypes_dir / "girl-avatar.bundle",
        bundle_name="hksr-girl-avatar",
        cab_name="CAB-hksr-girl-avatar",
        avatar_name="HKSR_Girl_Generic_Avatar",
        asset_address="assets/archetypes/girl.avatar",
        skeleton_nodes=avatar_nodes,
        root_motion_bone_path="Main/Root_M",
    )

    result = {
        "defaults": str(defaults_path),
        "core_bones": len(core_nodes),
        "brow_clips": len(brow_clips),
        "eye_clips": len(eye_clips),
        "mouth_clips": len(mouth_clips),
        "avatar": avatar_info,
    }

    if test_clip_out is not None:
        # Build a tiny 2-frame DenseClip moving Main/Root_M to (0.0, 0.77, 0.0) and eye_L to (0.01, 0.02, 0.03)
        test_info = build_clip_bundle(
            output_path=test_clip_out,
            bundle_name="hksr-test-dense-clip",
            cab_name="CAB-hksr-test-dense-clip",
            clips=[
                {
                    "name": "HKSR_Test_DenseMove",
                    "address": "hksr_test_densemove",
                    "sample_rate": 30.0,
                    "stop_time": 1.0,
                    "looping": True,
                    "bindings": [
                        {"path": "Main/Root_M", "attr": 1},
                        {"path": "joint_face/eye_All_L/eye_L", "attr": 1},
                    ],
                    "frames": [
                        [0.0, 0.77, 0.0, 0.01, 0.02, 0.03],
                        [0.0, 0.77, 0.0, 0.01, 0.02, 0.03],
                    ],
                }
            ],
        )
        result["test_dense_clip"] = test_info

    return result


def load_face_rest_and_masks(probe_path: Path) -> tuple[dict[str, tuple[list[float], list[float], list[float]]], dict[str, set[str]]]:
    """Load facial rest TRS (relative to joint_skin_GRP) and per-track mask bone sets from probe JSON."""
    data = json.loads(probe_path.read_text(encoding="utf-8"))
    by_kind: dict[str, list[dict]] = {}
    for ev in data:
        d = ev.get("data")
        if isinstance(d, dict) and "kind" in d:
            by_kind.setdefault(d["kind"], []).append(d)

    skel_nodes = by_kind["phase5-skeleton-ref"][0]["nodes"]
    face_prefix = "Main/Root_M/Spine1_M/Spine2_M/Chest_M/Neck_M/Head_M/joint_skin_GRP/"
    face_rest: dict[str, tuple[list[float], list[float], list[float]]] = {}
    for n in skel_nodes:
        p = n["path"]
        if p.startswith(face_prefix):
            face_rest[p[len(face_prefix):]] = (list(n["pos"]), list(n["rot"]), list(n["scale"]))

    masks_raw = by_kind["phase5-graph-emotion-ref"][0]["masks"]
    track_masks = {
        "brow": {p for p in (masks_raw["LeftBrowMask"]["active"] + masks_raw["RightBrowMask"]["active"]) if p in face_rest and p != "joint_face"},
        "eye": {p for p in (masks_raw["EyeMask"]["active"] + masks_raw["LeftEyeMask"]["active"] + masks_raw["RightEyeMask"]["active"]) if p in face_rest and p != "joint_face"},
        "mouth": {p for p in masks_raw["MouthMask"]["active"] if p in face_rest and p != "joint_face"},
    }
    return face_rest, track_masks


def make_emo_clip_spec(
    sampled: dict,
    out_name: str,
    track: str,
    face_rest: dict[str, tuple[list[float], list[float], list[float]]],
    track_masks: dict[str, set[str]],
) -> dict:
    """Convert one sampled static expression pose into a full-mask m_DenseClip spec with neutral reference pose."""
    moved: dict[str, dict] = {}
    for b in sampled.get("bones", []):
        p = b["path"]
        if p in face_rest:
            moved[p] = b

    bone_paths = sorted(track_masks[track] | set(moved.keys()))
    bindings: list[dict] = []
    row: list[float] = []
    ref_row: list[float] = []
    for p in bone_paths:
        rest_pos, rest_rot, rest_scl = face_rest[p]
        ov = moved.get(p)
        pos = ov["p"][0] if (ov and "p" in ov and ov["p"]) else rest_pos
        rot = ov["r"][0] if (ov and "r" in ov and ov["r"]) else rest_rot
        scl = ov["s"][0] if (ov and "s" in ov and ov["s"]) else rest_scl
        # Align quaternion hemisphere with rest pose to avoid unnecessary flips during additive blending
        dot = sum(float(a) * float(b) for a, b in zip(rot, rest_rot))
        if dot < 0.0:
            rot = [-float(v) for v in rot]
        bindings.append({"path": p, "attr": 1})
        row.extend(float(v) for v in pos)
        ref_row.extend(float(v) for v in rest_pos)
        bindings.append({"path": p, "attr": 2})
        row.extend(float(v) for v in rot)
        ref_row.extend(float(v) for v in rest_rot)
        bindings.append({"path": p, "attr": 3})
        row.extend(float(v) for v in scl)
        ref_row.extend(float(v) for v in rest_scl)

    fps = float(sampled.get("fps", 60.0) or 60.0)
    length = float(sampled.get("length", 1.0 / fps) or (1.0 / fps))
    return {
        "name": out_name,
        "address": out_name.lower(),
        "sample_rate": fps,
        "stop_time": max(length, 1.0 / fps),
        "looping": False,
        "has_root_motion": False,
        "bindings": bindings,
        "frames": [row, list(row)],
        "reference_pose": ref_row,
    }


def make_face_default_clip_spec(
    out_name: str,
    track: str,
    face_rest: dict[str, tuple[list[float], list[float], list[float]]],
    track_masks: dict[str, set[str]],
    fps: float = 60.0,
) -> dict:
    """Build a Layer-0 override default expression clip matching a character's exact facial rest pose."""
    bone_paths = sorted(p for p in track_masks[track] if p in face_rest)
    bindings: list[dict] = []
    row: list[float] = []
    for p in bone_paths:
        rest_pos, rest_rot, rest_scl = face_rest[p]
        bindings.append({"path": p, "attr": 1})
        row.extend(float(v) for v in rest_pos)
        bindings.append({"path": p, "attr": 2})
        row.extend(float(v) for v in rest_rot)
        bindings.append({"path": p, "attr": 3})
        row.extend(float(v) for v in rest_scl)
    return {
        "name": out_name,
        "address": out_name.lower(),
        "sample_rate": float(fps),
        "stop_time": 1.0 / float(fps),
        "looping": False,
        "has_root_motion": False,
        "bindings": bindings,
        "frames": [row, list(row)],
        "reference_pose": list(row),
    }


def make_motion_clip_spec(
    clip_name: str,
    bone_paths: list[str],
    frames_trs: list[list[list[float]]],
    fps: float = 30.0,
    looping: bool = False,
    has_root_motion: bool = False,
    skip_static_bones: bool = True,
) -> dict:
    """Convert multi-frame sampled bone TRS rows ([px,py,pz,rx,ry,rz,rw,sx,sy,sz]) into m_DenseClip spec with quaternion sign continuity."""
    assert len(frames_trs) >= 2, f"Motion clip {clip_name} requires >= 2 frames"
    num_bones = len(bone_paths)
    active_indices: list[int] = []
    for bi in range(num_bones):
        if not skip_static_bones or bone_paths[bi] in ("Main", "Main/Root_M"):
            active_indices.append(bi)
            continue
        f0 = frames_trs[0][bi]
        changed = False
        for row in frames_trs[1:]:
            fi = row[bi]
            # Compare pos & scale directly; compare quat ignoring sign
            if any(abs(fi[k] - f0[k]) > 1e-5 for k in (0, 1, 2, 7, 8, 9)):
                changed = True
                break
            dot = sum(fi[k] * f0[k] for k in (3, 4, 5, 6))
            if abs(dot) < 0.999999:
                changed = True
                break
        if changed:
            active_indices.append(bi)

    bindings: list[dict] = []
    for bi in active_indices:
        p = bone_paths[bi]
        bindings.append({"path": p, "attr": 1})
        bindings.append({"path": p, "attr": 2})
        bindings.append({"path": p, "attr": 3})

    prev_quats: dict[int, list[float]] = {}
    out_frames: list[list[float]] = []
    for raw_frame in frames_trs:
        out_row: list[float] = []
        for bi in active_indices:
            trs = raw_frame[bi]
            pos = [float(trs[0]), float(trs[1]), float(trs[2])]
            rot = [float(trs[3]), float(trs[4]), float(trs[5]), float(trs[6])]
            scl = [float(trs[7]), float(trs[8]), float(trs[9])]
            if bi in prev_quats:
                pq = prev_quats[bi]
                if sum(a * b for a, b in zip(pq, rot)) < 0.0:
                    rot = [-v for v in rot]
            prev_quats[bi] = rot
            out_row.extend(pos)
            out_row.extend(rot)
            out_row.extend(scl)
        out_frames.append(out_row)

    stop_time = (len(out_frames) - 1) / float(fps)
    return {
        "name": clip_name,
        "address": clip_name.lower(),
        "sample_rate": float(fps),
        "stop_time": stop_time,
        "looping": looping,
        "has_root_motion": has_root_motion,
        "bindings": bindings,
        "frames": out_frames,
    }


def build_girl_expressions_bundle(probe_path: Path, extracted_path: Path, output_path: Path) -> dict:
    face_rest, track_masks = load_face_rest_and_masks(probe_path)
    events = json.loads(extracted_path.read_text(encoding="utf-8"))
    emos_by_name = {
        ev["data"]["name"]: ev["data"]
        for ev in events
        if isinstance(ev.get("data"), dict) and ev["data"].get("kind") == "emo-clip-data"
    }

    clips: list[dict] = []
    for name, sampled in sorted(emos_by_name.items()):
        if not name.startswith("Emo_Girl_"):
            continue
        track = "brow" if "_Brow_" in name else ("eye" if "_Eye_" in name else "mouth")
        clips.append(make_emo_clip_spec(sampled, name, track, face_rest, track_masks))

    # Add archetype-standard Girl blink clip (zero character-specific name)
    blink_src = emos_by_name.get("Emo_Klara_00_Close01_Eye")
    assert blink_src is not None, "Missing Close01 eye sample for Emo_Girl_Eye_02_Blink"
    clips.append(make_emo_clip_spec(blink_src, "Emo_Girl_Eye_02_Blink", "eye", face_rest, track_masks))

    for c in clips:
        assert "Klara" not in c["name"] and "Sparkle" not in c["name"], f"Leaked specific character in {c['name']}"

    res = build_clip_bundle(
        output_path=output_path,
        bundle_name="hksr-girl-expressions",
        cab_name="CAB-hksr-girl-expressions",
        clips=clips,
    )
    raw = output_path.read_bytes()
    assert b"Klara" not in raw and b"Sparkle" not in raw, "Specific character bytes leaked into girl-expressions.bundle!"
    return res


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_girl = sub.add_parser("girl-base", help="Build girl-defaults.json, girl-avatar.bundle, and optional test DenseClip")
    p_girl.add_argument("--probe", type=Path, default=Path(".local/work/schema3-probe/probe-results-13168.json"))
    p_girl.add_argument("--archetypes-dir", type=Path, default=Path("character-framework/assets/archetypes"))
    p_girl.add_argument("--test-clip", type=Path, default=None)

    p_gemo = sub.add_parser("girl-expressions", help="Build girl-expressions.bundle from extracted clip samples")
    p_gemo.add_argument("--probe", type=Path, default=Path(".local/work/schema3-probe/probe-results-13168.json"))
    p_gemo.add_argument("--extracted", type=Path, default=Path(".local/work/schema3-probe/extracted-clips-gen11.json"))
    p_gemo.add_argument("--output", type=Path, default=Path("character-framework/assets/archetypes/girl-expressions.bundle"))

    p_clips = sub.add_parser("clips", help="Build a pure AnimationClip UnityFS6 bundle from sampled JSON")
    p_clips.add_argument("--input", type=Path, required=True)
    p_clips.add_argument("--output", type=Path, required=True)
    p_clips.add_argument("--bundle-name", required=True)
    p_clips.add_argument("--cab-name", required=True)

    args = parser.parse_args()
    if args.cmd == "girl-base":
        res = build_girl_defaults_and_avatar(args.probe, args.archetypes_dir, args.test_clip)
        print(json.dumps(res, indent=2, ensure_ascii=False))
    elif args.cmd == "girl-expressions":
        res = build_girl_expressions_bundle(args.probe, args.extracted, args.output)
        print(json.dumps(res, indent=2, ensure_ascii=False))
    elif args.cmd == "clips":
        clips = json.loads(args.input.read_text(encoding="utf-8"))
        res = build_clip_bundle(args.output, args.bundle_name, args.cab_name, clips)
        print(json.dumps(res, indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
