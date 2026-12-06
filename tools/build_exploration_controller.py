"""Build a self-authored UnityFS6 exploration RuntimeAnimatorController bundle.

Generates a single-layer (`Base Layer`) AnimatorController matching the exploration
locomotion state machine contract (22 parameters, 20 states, BlendTrees, transitions,
and optional RPG.Client StateMachineBehaviour bindings) with 30 empty placeholder
AnimationClip slots serialized in the exact HSR Unity 2019.4.34f1\\n2 binary layout
(enableTypeTree = false, zero external CABs, zero copied game assets/meshes/curves).

Usage:
  py -3.11 character-framework/tools/build_exploration_controller.py
  py -3.11 character-framework/tools/build_exploration_controller.py --verify
  py -3.11 character-framework/tools/build_exploration_controller.py \\
      --output my-character/controller.bundle \\
      --asset-address assets/my-character/exploration.controller \\
      --controller-name MyChar_Exploration_AniController
"""
from __future__ import annotations

import argparse
import copy
import hashlib
import importlib
import json
import struct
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

# Patch UnityPy's UnityVersion parser to tolerate HSR's "2019.4.34f1\n2" tag when verifying.
_ORIG_UV_FROM_STR = UnityVersion.from_str
UnityVersion.from_str = classmethod(lambda cls, v: _ORIG_UV_FROM_STR(v.splitlines()[0]))

DEFAULT_SPEC = Path(__file__).resolve().with_name("exploration-base-controller.spec.json")
DEFAULT_OUTPUT = Path(__file__).resolve().parents[1] / "assets" / "exploration-base-controller.bundle"
BUNDLE_ENGINE_VERSION = "2019.4.34f1"
SERIALIZED_UNITY_VERSION = "2019.4.34f1\n2"
CAB_NAME = "CAB-hksr-exploration-base-controller"

# Exact CN 4.7.0 / Unity 2019.4.34f1\n2 native class type hashes (verified against
# live-loaded bundles in StarRail.exe).
ENGINE_TYPE_HASHES = {
    74: bytes.fromhex("ac7aca4d7af2d1c1a4498e0fc82da456"),   # AnimationClip (HSR ACL/int16 layout)
    91: bytes.fromhex("fc82e38aa4ec91a42bead3793b8ad3a8"),   # AnimatorController
    115: bytes.fromhex("f46e8e30ecc293493f18ab27134210ee"),  # MonoScript
    142: bytes.fromhex("97da5f4688e45a57c8b42d4f42497297"),  # AssetBundle
}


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


def _make_serialized_type(class_id: int, old_type_hash: bytes,
                          script_type_index: int = -1, script_id: bytes | None = None):
    st = object.__new__(SERIALIZED.SerializedType)
    st.class_id = class_id
    st.is_stripped_type = False
    st.script_type_index = script_type_index
    st.node = None
    st.script_id = script_id
    st.old_type_hash = old_type_hash
    st.type_dependencies = ()
    st.m_ClassName = None
    st.m_NameSpace = None
    st.m_AssemblyName = None
    return st


def _make_script_identifier(file_index: int, path_id: int):
    ident = object.__new__(SERIALIZED.LocalSerializedObjectIdentifier)
    ident.local_serialized_file_index = file_index
    ident.local_identifier_in_file = path_id
    return ident


def _new_serialized_file(parent, cab_name: str):
    asset = object.__new__(SerializedFile)
    File.__init__(asset, parent=parent, name=cab_name)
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
    asset._enable_type_tree = False
    asset.types, asset.script_types, asset.externals = [], [], []
    asset.ref_types, asset.objects, asset._cache = [], {}, {}
    asset.big_id_enabled, asset.unknown = 0, 0
    asset.userInformation = ""
    asset.flags = 4
    return asset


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


def _serialize_hsr_empty_clip(clip_node, clip_name: str, looping: bool) -> bytes:
    """Serialize an empty placeholder AnimationClip in exact HSR 2019.4.34f1\\n2 layout.

    Verified byte-for-byte against 88/88 HSR AnimationClips (hash ac7aca4d7af2d1c1a4498e0fc82da456):
      - m_MuscleClip.m_Clip.data inserts 12B empty m_ACLClip (0, 0, 0) before m_ConstantClip
      - m_MuscleClip.m_IndexArray uses 200 x int16 (-1) instead of int32
      - m_MuscleClip appends 16B (u32 0, u32 0, f32 +inf, f32 -inf) after aligned bool flags
      - EOF appends 4B (u32 0) after m_Events
    """
    w = EndianBinaryWriter(endian="<")
    # Header up to m_MuscleClipSize
    w.write_aligned_string(clip_name)
    w.write_boolean(False)  # m_Legacy
    w.write_boolean(False)  # m_Compressed
    w.write_boolean(True)   # m_UseHighQualityCurve
    w.align_stream()
    for _ in range(7):  # 7 empty legacy curve vectors
        w.write_int(0)
    w.write_float(30.0)  # m_SampleRate
    w.write_int(0)       # m_WrapMode
    # m_Bounds (AABB: center float3 + extent float3)
    w.write_bytes(struct.pack("<6f", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0))

    # Build m_MuscleClip bytes separately so we can compute a safe 16-byte-aligned Blob size.
    mc_w = EndianBinaryWriter(endian="<")
    mc_node = next(c for c in clip_node.m_Children if c.m_Name == "m_MuscleClip")
    dp_node = next(c for c in mc_node.m_Children if c.m_Name == "m_DeltaPose")
    xf_node = next(c for c in mc_node.m_Children if c.m_Name == "m_StartX")

    TypeTreeHelper.write_typetree(_empty_human_pose(), dp_node, mc_w)  # exact 1088 bytes
    for _ in range(4):  # m_StartX, m_StopX, m_LeftFootStartX, m_RightFootStartX
        TypeTreeHelper.write_typetree(_identity_xform(), xf_node, mc_w)
    mc_w.write_bytes(struct.pack("<3f", 0.0, 0.0, 0.0))  # m_AverageSpeed

    # m_Clip.data:
    # m_StreamedClip: data=[+inf, 0], curveCount=0 (matches standard empty StreamedClip)
    mc_w.write_bytes(struct.pack("<IIII", 2, 0x7F800000, 0, 0))
    # m_DenseClip: frameCount=0, curveCount=0, sampleRate=30.0, beginTime=0.0, sampleArray=[]
    mc_w.write_bytes(struct.pack("<IIffI", 0, 0, 30.0, 0.0, 0))
    # HSR m_ACLClip (empty): data=[], curveCount=0, type=0
    mc_w.write_bytes(struct.pack("<III", 0, 0, 0))
    # m_ConstantClip: data=[]
    mc_w.write_int(0)

    # Timing scalars: finite 1.0s duration so normalizedTime/exit-time math is always finite
    mc_w.write_bytes(struct.pack("<6f", 0.0, 1.0, 0.0, 0.0, 0.0, 0.0))
    # HSR m_IndexArray: 200 x int16(-1) (400 bytes, already 4-byte aligned)
    mc_w.write_int(200)
    mc_w.write_bytes(struct.pack("<200h", *([-1] * 200)))
    # m_ValueArrayDelta=[], m_ValueArrayReferencePose=[]
    mc_w.write_int(0)
    mc_w.write_int(0)
    # 11 ClipMuscleConstant booleans + 1 pad byte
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
    # In-memory Blob size for empty ClipMuscleConstant is 2168 bytes (verified against real HSR
    # clips: 3848 - 1680 curve bytes = 2168). Reserve 16-byte-aligned headroom (2560 B).
    blob_size = max(2560, ((len(mc_bytes) + 1024 + 15) & ~15))
    w.write_u_int(blob_size)
    w.write_bytes(mc_bytes)

    # m_ClipBindingConstant: genericBindings=[], pptrCurveMapping=[]
    w.write_int(0)
    w.write_int(0)
    # m_HasGenericRootTransform=False, m_HasMotionFloatCurves=False + 2 pad bytes
    w.write_boolean(False)
    w.write_boolean(False)
    w.align_stream()
    # m_Events=[]
    w.write_int(0)
    # HSR extra trailing uint32
    w.write_u_int(0)
    return w.bytes


def _verify_hsr_clip_raw(raw: bytes, clip_node) -> tuple[str, float, int]:
    """Parse an HSR AnimationClip raw buffer strictly to EOF and return (name, stop_time, index_count)."""
    cfg = TypeTreeHelper.TypeTreeConfig(as_dict=True)
    r = EndianBinaryReader(raw, endian="<")
    name = ""
    mc_node = None
    mc_size = 0
    for ch in clip_node.m_Children:
        if ch.m_Name == "m_MuscleClip":
            mc_node = ch
            break
        val = TypeTreeHelper.read_value(ch, r, cfg)
        if ch.m_Name == "m_Name":
            name = val
        elif ch.m_Name == "m_MuscleClipSize":
            mc_size = val
    assert mc_node is not None
    mc_start = r.Position
    stop_time = 0.0
    idx_count = 0
    for ch in mc_node.m_Children:
        if ch.m_Name == "m_Clip":
            for cch in ch.m_Children[0].m_Children:
                if cch.m_Name == "m_ConstantClip":
                    acl = struct.unpack_from("<III", raw, r.Position)
                    assert acl == (0, 0, 0), f"Expected empty ACLClip, got {acl}"
                    r.Position += 12
                TypeTreeHelper.read_value(cch, r, cfg)
        elif ch.m_Name == "m_IndexArray":
            idx_count = r.read_int()
            assert idx_count == 200, f"Expected 200 index entries, got {idx_count}"
            r.Position += idx_count * 2
            r.align_stream()
        else:
            val = TypeTreeHelper.read_value(ch, r, cfg)
            if ch.m_Name == "m_StopTime":
                stop_time = val
    r.align_stream()
    extra_mc = struct.unpack_from("<IIff", raw, r.Position)
    assert extra_mc[0] == 0 and extra_mc[1] == 0, f"Unexpected HSR extra_mc header: {extra_mc}"
    r.Position += 16
    mc_serialized = r.Position - mc_start
    assert mc_size >= mc_serialized + 384, f"m_MuscleClipSize {mc_size} too small for {mc_serialized}B"
    found_mc = False
    for ch in clip_node.m_Children:
        if ch.m_Name == "m_MuscleClip":
            found_mc = True
            continue
        if found_mc:
            TypeTreeHelper.read_value(ch, r, cfg)
    assert len(raw) - r.Position == 4, f"Expected 4B HSR trailer, got {len(raw) - r.Position}B"
    assert r.read_u_int() == 0, "Expected 0 HSR trailer"
    return name, stop_time, idx_count


def _pack_mono_behaviour_raw(script_path_id: int, payload: bytes) -> bytes:
    header = struct.pack("<iqiiqi", 0, 0, 1, 0, script_path_id, 0)
    return header + payload


def _pptr(path_id: int) -> dict:
    return {"m_FileID": 0, "m_PathID": path_id}


def build_bundle(
    spec_path: Path,
    output_path: Path,
    controller_name: str | None = None,
    asset_address: str | None = None,
    bundle_name: str | None = None,
    cab_name: str = CAB_NAME,
    include_game_behaviours: bool = True,
) -> dict:
    spec = json.loads(spec_path.read_text(encoding="utf-8"))
    if spec.get("format") != "hksr.exploration-controller-spec":
        raise ValueError(f"Unsupported spec format: {spec.get('format')}")

    ctrl_name = controller_name or spec["controller_name"]
    addr = (asset_address or spec["asset_address"]).lower()
    bname = bundle_name or output_path.stem
    uv = UnityVersion.from_str(BUNDLE_ENGINE_VERSION)

    node_ab = get_typetree_node(142, uv)
    node_ctrl = get_typetree_node(91, uv)
    node_clip = get_typetree_node(74, uv)
    node_script = get_typetree_node(115, uv)

    bundle = object.__new__(BundleFile)
    File.__init__(bundle, name=bname)
    bundle.signature = "UnityFS"
    bundle.version = 6
    bundle.version_player = "5.x.x"
    bundle.version_engine = BUNDLE_ENGINE_VERSION
    bundle.dataflags = ArchiveFlagsOld(64)
    bundle._block_info_flags = 64
    bundle._uses_block_alignment = False

    asset = _new_serialized_file(bundle, cab_name)

    # Register base SerializedTypes (native HSR hashes, enable_type_tree = False)
    tid_ab = len(asset.types)
    asset.types.append(_make_serialized_type(142, ENGINE_TYPE_HASHES[142]))
    tid_ctrl = len(asset.types)
    asset.types.append(_make_serialized_type(91, ENGINE_TYPE_HASHES[91]))
    tid_clip = len(asset.types)
    asset.types.append(_make_serialized_type(74, ENGINE_TYPE_HASHES[74]))
    tid_script = len(asset.types)
    asset.types.append(_make_serialized_type(115, ENGINE_TYPE_HASHES[115]))

    # 1. Create unique empty placeholder AnimationClips (PathIDs 100..)
    slot_names: list[str] = spec["slot_names"]
    clip_pid_by_name: dict[str, int] = {}
    looping_slots = {
        "HKSR_StandBy", "HKSR_WalkDown30", "HKSR_Walk", "HKSR_WalkUp30",
        "HKSR_RunDown30", "HKSR_Run", "HKSR_RunUp30", "HKSR_FastRun",
    }
    next_pid = 100
    preload_ptrs: list[dict] = []
    for name in slot_names:
        if name in clip_pid_by_name:
            continue
        pid = next_pid
        next_pid += 1
        clip_pid_by_name[name] = pid
        clip_raw = _serialize_hsr_empty_clip(node_clip, name, name in looping_slots)
        _add_raw_object(asset, pid, tid_clip, clip_raw)
        preload_ptrs.append(_pptr(pid))

    slot_clip_ptrs = [_pptr(clip_pid_by_name[name]) for name in slot_names]

    # 2. Optionally emit the 6 MonoScripts + 18 StateMachineBehaviour MonoBehaviours
    beh_ptrs: list[dict] = []
    beh_ranges = []
    beh_indices: list[int] = []
    if include_game_behaviours:
        script_pid_by_cls: dict[str, int] = {}
        beh_tid_by_cls: dict[str, int] = {}
        next_script_pid = 200
        for s_idx, sc in enumerate(spec["scripts"]):
            spid = next_script_pid
            next_script_pid += 1
            script_pid_by_cls[sc["class_name"]] = spid
            ms_val = _defaults(node_script)
            ms_val["m_Name"] = sc["name"]
            ms_val["m_ExecutionOrder"] = sc["execution_order"]
            ms_val["m_PropertiesHash"] = {
                f"bytes[{i}]": sc["properties_hash_bytes"][i] for i in range(16)
            }
            ms_val["m_ClassName"] = sc["class_name"]
            ms_val["m_Namespace"] = sc["namespace"]
            ms_val["m_AssemblyName"] = sc["assembly_name"]
            _add_typetree_object(asset, spid, tid_script, ms_val, node_script)
            preload_ptrs.append(_pptr(spid))

            st_mb = _make_serialized_type(
                114,
                bytes.fromhex(sc["old_type_hash_hex"]),
                script_type_index=s_idx,
                script_id=bytes.fromhex(sc["script_id_hex"]),
            )
            beh_tid_by_cls[sc["class_name"]] = len(asset.types)
            asset.types.append(st_mb)
            asset.script_types.append(_make_script_identifier(0, spid))

        next_beh_pid = 300
        for beh in spec["behaviours"]:
            bpid = next_beh_pid
            next_beh_pid += 1
            cls = beh["script_class"]
            raw = _pack_mono_behaviour_raw(script_pid_by_cls[cls], bytes.fromhex(beh["payload_hex"]))
            _add_raw_object(asset, bpid, beh_tid_by_cls[cls], raw)
            beh_ptrs.append(_pptr(bpid))
            preload_ptrs.append(_pptr(bpid))

        for r in spec["behaviour_ranges"]:
            beh_ranges.append((
                {"m_StateID": r["state_id"], "m_LayerIndex": r["layer_index"]},
                {"m_StartIndex": r["start_index"], "m_Count": r["count"]},
            ))
        beh_indices = list(spec["behaviour_indices"])

    # 3. Emit the AnimatorController object (PathID = 2)
    ctrl_pid = 2
    ctrl_val = _defaults(node_ctrl)
    ctrl_val["m_Name"] = ctrl_name
    ctrl_val["m_Controller"] = copy.deepcopy(spec["controller"])
    ctrl_val["m_TOS"] = [(int(h), str(s)) for h, s in spec["tos"]]
    ctrl_val["m_AnimationClips"] = slot_clip_ptrs
    ctrl_val["m_StateMachineBehaviourVectorDescription"] = {
        "m_StateMachineBehaviourRanges": beh_ranges,
        "m_StateMachineBehaviourIndices": beh_indices,
    }
    ctrl_val["m_StateMachineBehaviours"] = beh_ptrs
    ctrl_val["m_MultiThreadedStateMachine"] = True
    # Unity allocates an in-memory Blob arena of m_ControllerSize bytes (~1.95x serialized size
    # on 64-bit due to OffsetPtr/struct padding; e.g. 29014B for 14896B serialized in official
    # 2-layer controllers). Reserve generous 16-byte-aligned headroom.
    ctrl_node_sub = next(c for c in node_ctrl.m_Children if c.m_Name == "m_Controller")
    ctrl_serialized_len = _measure_typetree(ctrl_val["m_Controller"], ctrl_node_sub)
    ctrl_val["m_ControllerSize"] = ((ctrl_serialized_len * 2 + 4096 + 15) & ~15)
    _add_typetree_object(asset, ctrl_pid, tid_ctrl, ctrl_val, node_ctrl)

    # 4. Emit the AssetBundle manifest object (PathID = 1)
    ab_val = _defaults(node_ab)
    ab_val["m_Name"] = bname
    ab_val["m_AssetBundleName"] = bname
    ab_val["m_PreloadTable"] = [_pptr(ctrl_pid)] + preload_ptrs
    ab_val["m_Container"] = [
        (
            addr,
            {
                "preloadIndex": 0,
                "preloadSize": len(ab_val["m_PreloadTable"]),
                "asset": _pptr(ctrl_pid),
            },
        )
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
        "sha256_12": hashlib.sha256(raw_bundle).hexdigest()[:12].upper(),
        "asset_address": addr,
        "controller_name": ctrl_name,
        "layers": len(ctrl_val["m_Controller"]["m_LayerArray"]),
        "clip_slots": len(slot_clip_ptrs),
        "unique_clips": len(clip_pid_by_name),
        "behaviours": len(beh_ptrs),
        "externals": len(asset.externals),
    }


def _extract_unityfs6_entries(raw: bytes) -> dict[str, bytes]:
    """Parse an uncompressed UnityFS v6 unaligned bundle (same layout as Unity 2019.4.34f1)."""
    pos = 0
    sig_end = raw.index(b"\x00", pos)
    sig = raw[pos:sig_end].decode("ascii")
    assert sig == "UnityFS", f"Expected UnityFS signature, got {sig!r}"
    pos = sig_end + 1
    (ver,) = struct.unpack_from(">I", raw, pos)
    assert ver == 6, f"Expected UnityFS v6, got {ver}"
    pos += 4
    pos = raw.index(b"\x00", pos) + 1
    pos = raw.index(b"\x00", pos) + 1
    bundle_size, csize, usize, flags = struct.unpack_from(">QIII", raw, pos)
    pos += 20
    assert bundle_size == len(raw), f"Header size {bundle_size} != actual {len(raw)}"
    assert (flags & 0x3F) == 0, f"Expected uncompressed blocksInfo, flags=0x{flags:x}"
    assert csize == usize
    info = raw[pos:pos + csize]
    data_start = pos + csize

    ipos = 16
    (block_count,) = struct.unpack_from(">I", info, ipos)
    ipos += 4
    blocks = []
    for _ in range(block_count):
        bu, bc, bf = struct.unpack_from(">IIH", info, ipos)
        ipos += 10
        assert (bf & 0x3F) == 0 and bu == bc
        blocks.append(bc)
    stream = raw[data_start:data_start + sum(blocks)]

    (node_count,) = struct.unpack_from(">I", info, ipos)
    ipos += 4
    entries: dict[str, bytes] = {}
    for _ in range(node_count):
        off, sz, _nflags = struct.unpack_from(">QQI", info, ipos)
        ipos += 20
        n_end = info.index(b"\x00", ipos)
        name = info[ipos:n_end].decode("utf-8")
        ipos = n_end + 1
        entries[name] = stream[off:off + sz]
    return entries


def verify_bundle(bundle_path: Path, expect_behaviours: bool = True) -> dict:
    raw = bundle_path.read_bytes()
    entries = _extract_unityfs6_entries(raw)
    assert len(entries) == 1, f"Expected 1 CAB entry, got {len(entries)}"
    cab_name, cab_bytes = next(iter(entries.items()))
    af = SerializedFile(EndianBinaryReader(cab_bytes), name=cab_name)
    assert af.unity_version == SERIALIZED_UNITY_VERSION, f"Unexpected unity_version: {af.unity_version!r}"
    assert af._enable_type_tree is False, "Expected enable_type_tree=False for native HSR deserialization"
    assert len(af.externals) == 0, f"Expected 0 external CABs, got {len(af.externals)}"

    uv = UnityVersion.from_str(BUNDLE_ENGINE_VERSION)
    node_clip = get_typetree_node(74, uv)
    node_ctrl = get_typetree_node(91, uv)

    ab = next(o for o in af.objects.values() if o.type == ClassIDType.AssetBundle).read_typetree()
    ctrl_obj = next(o for o in af.objects.values() if o.type == ClassIDType.AnimatorController)
    ctrl = ctrl_obj.read_typetree()
    clip_objs = [o for o in af.objects.values() if o.type == ClassIDType.AnimationClip]

    layers = ctrl["m_Controller"]["m_LayerArray"]
    sm0 = ctrl["m_Controller"]["m_StateMachineArray"][0]["data"]
    params = ctrl["m_Controller"]["m_Values"]["data"]["m_ValueArray"]
    assert len(layers) == 1, f"Expected 1 layer (Base Layer), got {len(layers)}"
    assert len(params) == 22, f"Expected 22 parameters, got {len(params)}"
    assert len(sm0["m_StateConstantArray"]) == 20, f"Expected 20 states, got {len(sm0['m_StateConstantArray'])}"
    assert len(ctrl["m_AnimationClips"]) == 32, f"Expected 32 clip slots, got {len(ctrl['m_AnimationClips'])}"
    assert len(clip_objs) == 30, f"Expected 30 unique placeholder clips, got {len(clip_objs)}"
    ctrl_node_sub = next(c for c in node_ctrl.m_Children if c.m_Name == "m_Controller")
    ctrl_ser_len = _measure_typetree(ctrl["m_Controller"], ctrl_node_sub)
    assert ctrl["m_ControllerSize"] >= ctrl_ser_len * 2, "m_ControllerSize needs blob headroom"

    if expect_behaviours:
        assert len(ctrl["m_StateMachineBehaviours"]) == 18, "Expected 18 StateMachineBehaviours"
    else:
        assert len(ctrl["m_StateMachineBehaviours"]) == 0, "Expected 0 StateMachineBehaviours"
    for _h, s in ctrl["m_TOS"]:
        assert "Riboon" not in s and "Klara" not in s and "Assets/AsbRes" not in s, f"Unexpected TOS entry: {s}"
    for co in clip_objs:
        cname, stop_time, idx_cnt = _verify_hsr_clip_raw(co.get_raw_data(), node_clip)
        assert cname.startswith("HKSR_"), f"Unexpected clip name: {cname}"
        assert stop_time == 1.0 and idx_cnt == 200

    return {
        "verified": True,
        "path": str(bundle_path),
        "bytes": len(raw),
        "unity_version": af.unity_version,
        "enable_type_tree": af._enable_type_tree,
        "container": [k for k, _ in ab["m_Container"]],
        "controller": ctrl["m_Name"],
        "controller_blob_size": ctrl["m_ControllerSize"],
        "layers": len(layers),
        "params": len(params),
        "states": len(sm0["m_StateConstantArray"]),
        "clip_slots": len(ctrl["m_AnimationClips"]),
        "unique_clips": len(clip_objs),
        "behaviours": len(ctrl["m_StateMachineBehaviours"]),
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Build HKSR exploration AnimatorController bundle.")
    parser.add_argument("--spec", type=Path, default=DEFAULT_SPEC)
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument("--controller-name", default=None)
    parser.add_argument("--asset-address", default=None)
    parser.add_argument("--bundle-name", default=None)
    parser.add_argument("--cab-name", default=CAB_NAME)
    parser.add_argument("--no-game-behaviours", action="store_true")
    parser.add_argument("--verify", action="store_true")
    args = parser.parse_args(argv)

    if args.verify:
        result = verify_bundle(args.output, expect_behaviours=not args.no_game_behaviours)
        print(json.dumps(result, indent=2))
        return 0

    built = build_bundle(
        args.spec,
        args.output,
        controller_name=args.controller_name,
        asset_address=args.asset_address,
        bundle_name=args.bundle_name,
        cab_name=args.cab_name,
        include_game_behaviours=not args.no_game_behaviours,
    )
    verified = verify_bundle(args.output, expect_behaviours=not args.no_game_behaviours)
    print(json.dumps({"built": built, "verified": verified}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
