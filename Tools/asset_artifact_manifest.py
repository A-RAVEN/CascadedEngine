#!/usr/bin/env python3
"""Shared ASSET-06 artifact manifest, importHash, DDC key and cache-config helpers.

Imported by Tools/check_assets.py, Tools/cascaded_project.py (and Tools/export_standalone.py).
Every importer MUST set ``sys.dont_write_bytecode = True`` BEFORE importing this module so that
invoking a script from a read-only Engine SDK never creates ``tools/__pycache__`` inside the SDK.

Byte-for-byte contract with Scripting/Managed/Assets/AssetArtifactManifest.cs:
  payload    = "v1|" + importerId + "|" + importerVersion + "|" + platform + "|" + sourceSha256 + "|" + metaSha256
  importHash = lowercase_hex(SHA256(UTF8(payload)))

``productPath`` ordering uses UTF-8 byte order (CompareUtf8Ordinal). Python ``str`` comparison is
Unicode code-point order, which is identical to UTF-8 byte order for every scalar value; we still
encode through UTF-8 explicitly so the intent is checked in tests.
"""
from __future__ import annotations

import hashlib
import json
import os
import re
import stat
import uuid
from pathlib import Path
from urllib.parse import urlparse

MANIFEST_FILE_NAME = "AssetArtifacts.json"
MANIFEST_SCHEMA_VERSION = 1
IMPORT_HASH_SCHEME = "v1"
META_EXT = ".meta"

RESTRICTED_SEGMENTS = {"obj", "bin"}
RESTRICTED_ARTIFACT_SEGMENTS = {"obj", "bin", ".cascaded", "caassets.shader-manifests"}
INVALID_EXT_CHARS = set('/\\ :*?"<>|')
INVALID_PATH_CHARS = set(':*?"<>|')

PLATFORM_RE = re.compile(r"^[a-z0-9_-]{1,32}$")
HEX64_RE = re.compile(r"^[0-9a-f]{64}$")
ENV_NAME_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
DRIVE_PREFIX_RE = re.compile(r"^[A-Za-z]:")

# Native / non-importable asset types that must NEVER appear as productPath in AssetArtifacts.json
# or become a DDC hydration target.
FORBIDDEN_ARTIFACT_PRODUCT_EXTS = {
    ".scene", ".mat", ".cue", ".mix", ".montage", ".rml", ".rcss", ".shlib", ".cs", ".meta",
}
BUILTIN_ARTIFACT_PRODUCT_EXTS = {".tex", ".mesh", ".skel", ".anim", ".aud", ".res"}
FORBIDDEN_ARTIFACT_SOURCE_EXTS = {".cs", ".slang", ".hslang", ".meta"}

MANIFEST_ENTRY_KEYS = (
    "assetGuid",
    "productPath",
    "sourcePath",
    "importerId",
    "importerVersion",
    "platform",
    "sourceSha256",
    "metaSha256",
    "importHash",
    "productSha256",
    "productSizeBytes",
)
MANIFEST_OPTIONAL_ENTRY_KEYS = (
    "subAssetKey",
    "productKind",
    "role",
    "dependencyGuids",
    "externalSourceHashes",
    "importSettingsHash",
)
MANIFEST_ALL_ENTRY_KEYS = set(MANIFEST_ENTRY_KEYS) | set(MANIFEST_OPTIONAL_ENTRY_KEYS)
MANIFEST_ROOT_KEYS = {"schemaVersion", "entries"}

# EditorProject.json "artifactCache" schema (shared by C# ArtifactCacheConfig, check_assets.py,
# cascaded_project.py). Plaintext credential keys are rejected with E_INSECURE_CACHE_CONFIG.
CACHE_CONFIG_SECTION = "artifactCache"
FORBIDDEN_CACHE_CONFIG_KEYS = {
    "token", "authtoken", "apikey", "secret", "password", "authorization",
    "credential", "credentials", "bearer",
}
ALLOWED_CACHE_CONFIG_KEYS = {
    "localDir", "remoteDir", "remoteUrl", "readOnly", "push", "authTokenEnvVar",
}
DEFAULT_CACHE_TOKEN_ENV = "CASCADED_ARTIFACT_CACHE_TOKEN"
DEFAULT_LOCAL_CACHE_REL = (".cascaded", "ddc")

CACHE_ERROR_CODE = "E_INSECURE_CACHE_CONFIG"
CACHE_CONFIG_INVALID_CODE = "E_ARTIFACT_CACHE_CONFIG"

# 1:1 aligned with Scripting.Managed.Assets.AssetTypeCapabilities.BuiltinPolicies
DEFAULT_IDENTITY_POLICIES: dict[str, tuple[str, str]] = {
    # EmbeddedHeader + RuntimeAssets (CAAssets)
    ".scene": ("embeddedHeader", "assets"),
    ".mat": ("embeddedHeader", "assets"),
    ".cue": ("embeddedHeader", "assets"),
    ".mix": ("embeddedHeader", "assets"),
    ".montage": ("embeddedHeader", "assets"),
    # SidecarMeta + SourceFiles (CAResources)
    ".png": ("sidecarMeta", "source"),
    ".jpg": ("sidecarMeta", "source"),
    ".jpeg": ("sidecarMeta", "source"),
    ".tga": ("sidecarMeta", "source"),
    ".bmp": ("sidecarMeta", "source"),
    ".obj": ("sidecarMeta", "source"),
    ".fbx": ("sidecarMeta", "source"),
    ".gltf": ("sidecarMeta", "source"),
    ".glb": ("sidecarMeta", "source"),
    ".slang": ("sidecarMeta", "source"),
    ".hslang": ("sidecarMeta", "source"),
    ".wav": ("sidecarMeta", "source"),
    ".ogg": ("sidecarMeta", "source"),
    ".mp3": ("sidecarMeta", "source"),
    ".flac": ("sidecarMeta", "source"),
    # None + SourceFiles (CAResources)
    ".cs": ("none", "source"),
    # None + RuntimeAssets (CAAssets)
    ".rml": ("none", "assets"),
    ".rcss": ("none", "assets"),
    ".shlib": ("none", "assets"),
    ".aud": ("none", "assets"),
    ".tex": ("none", "assets"),
    ".mesh": ("none", "assets"),
    ".skel": ("none", "assets"),
    ".anim": ("none", "assets"),
    ".res": ("none", "assets"),
    ".ttf": ("none", "assets"),
    ".ttc": ("none", "assets"),
    ".otf": ("none", "assets"),
}
BINARY_PRODUCT_EXTS = {".shlib", ".aud", ".tex", ".mesh", ".skel", ".anim", ".res"}


# ---------------------------------------------------------------------------
# Hashing / identity primitives
# ---------------------------------------------------------------------------

def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> tuple[str, int]:
    """Stream a file once, returning (lowercase hex sha256, byte length)."""
    digest = hashlib.sha256()
    size = 0
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(1024 * 1024)
            if not chunk:
                break
            digest.update(chunk)
            size += len(chunk)
    return digest.hexdigest(), size


def compute_import_hash(importer_id: str, importer_version: int, platform: str,
                        source_sha256: str, meta_sha256: str) -> str:
    payload = (
        f"{IMPORT_HASH_SCHEME}|{importer_id}|{int(importer_version)}|{platform}|"
        f"{source_sha256}|{meta_sha256}"
    )
    return sha256_bytes(payload.encode("utf-8"))


def compute_extended_import_hash(
    importer_id: str,
    importer_version: int,
    platform: str,
    source_sha256: str,
    meta_sha256: str,
    sub_asset_key: str = "",
    import_settings_hash: str = "",
    external_source_hashes: dict[str, str] | None = None,
    resolved_dependency_hashes: dict[str, str] | None = None,
) -> str:
    has_ext = bool(external_source_hashes)
    has_dep = bool(resolved_dependency_hashes)
    if not sub_asset_key and not import_settings_hash and not has_ext and not has_dep:
        return compute_import_hash(importer_id, importer_version, platform, source_sha256, meta_sha256)
    ext_part = ",".join(
        f"{k}={external_source_hashes[k]}"
        for k in sorted(external_source_hashes.keys(), key=utf8_sort_key)
    ) if has_ext and external_source_hashes else ""
    dep_part = ",".join(
        f"{k}={resolved_dependency_hashes[k]}"
        for k in sorted(resolved_dependency_hashes.keys(), key=utf8_sort_key)
    ) if has_dep and resolved_dependency_hashes else ""
    payload = (
        f"v2|{importer_id}|{int(importer_version)}|{platform}|"
        f"{source_sha256}|{meta_sha256}|{sub_asset_key or ''}|{import_settings_hash or ''}|{ext_part}|{dep_part}"
    )
    return sha256_bytes(payload.encode("utf-8"))


def utf8_sort_key(rel_path: str) -> bytes:
    """CompareUtf8Ordinal equivalent: sort key is the raw UTF-8 byte sequence."""
    return rel_path.encode("utf-8", errors="surrogatepass")


def is_valid_uuid(raw: object) -> str | None:
    if not isinstance(raw, str) or not raw.strip():
        return None
    try:
        parsed = uuid.UUID(raw.strip())
    except ValueError:
        return None
    if parsed.int == 0:
        return None
    return str(parsed)


def is_hex64(raw: object) -> bool:
    return isinstance(raw, str) and HEX64_RE.match(raw) is not None


def is_canonical_guid(raw: object) -> str | None:
    """Canonical lowercase hyphenated UUID (matches C# AssetArtifactPaths.IsCanonicalGuid)."""
    if not isinstance(raw, str):
        return None
    norm = is_valid_uuid(raw)
    if norm is None or raw != norm:
        return None
    return norm


def is_forbidden_credential_key(key: str) -> bool:
    """1:1 with C# ArtifactCacheConfig.IsForbiddenCredentialKey (letters/digits only, allow authTokenEnvVar)."""
    if not isinstance(key, str) or not key.strip():
        return False
    norm = "".join(ch.lower() for ch in key if ch.isalnum())
    if norm == "authtokenenvvar":
        return False
    if norm in FORBIDDEN_CACHE_CONFIG_KEYS:
        return True
    return any(tok in norm for tok in ("token", "secret", "password", "apikey"))


def is_platform(raw: object) -> bool:
    return isinstance(raw, str) and PLATFORM_RE.match(raw) is not None


# ---------------------------------------------------------------------------
# Path safety helpers
# ---------------------------------------------------------------------------

def is_restricted(rel: str) -> bool:
    for seg in rel.replace("\\", "/").split("/"):
        low = seg.lower()
        if low in RESTRICTED_SEGMENTS:
            return True
    return False


def is_reparse_point(path: Path) -> bool:
    """True for symlinks AND Windows junctions / mount points / any reparse point."""
    try:
        st = os.lstat(str(path))
    except OSError:
        return False
    if stat.S_ISLNK(st.st_mode):
        return True
    attrs = getattr(st, "st_file_attributes", 0)
    flag = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)
    return bool(attrs & flag)


def has_reparse_point_in_path(path: Path) -> Path | None:
    """Lexical ancestor walk using os.path.abspath (NO .resolve()) so junctions/symlinks are never erased."""
    try:
        lexical = Path(os.path.abspath(str(path)))
    except OSError:
        return None
    for anc in (lexical, *lexical.parents):
        if os.path.lexists(str(anc)) and is_reparse_point(anc):
            return anc
    return None


def find_reparse_component(root: Path, rel: str | None) -> Path | None:
    """Walk every existing component from ``root`` down to ``rel``; return first reparse point."""
    root_rep = has_reparse_point_in_path(root)
    if root_rep is not None:
        return root_rep
    if rel is None:
        return None
    cur = root
    for seg in rel.split("/"):
        if not seg:
            continue
        cur = cur / seg
        if os.path.lexists(str(cur)) and is_reparse_point(cur):
            return cur
    return None


def validate_relative_artifact_path(rel: object, label: str) -> str | None:
    """Return an error string when ``rel`` is not a safe POSIX relative artifact path."""
    if not isinstance(rel, str) or not rel:
        return f"{label} must be a non-empty string"
    if rel.strip() != rel:
        return f"{label} has leading/trailing whitespace"
    if any(ord(ch) < 0x20 or ord(ch) == 0x7F for ch in rel):
        return f"{label} contains control characters"
    if "\\" in rel:
        return f"{label} must use '/' separators (backslash rejected)"
    if rel.startswith("/"):
        return f"{label} must be relative (absolute path rejected)"
    if DRIVE_PREFIX_RE.match(rel):
        return f"{label} must not contain a drive prefix"
    if rel.endswith("/"):
        return f"{label} must not end with '/'"
    segments = rel.split("/")
    for seg in segments:
        if seg == "":
            return f"{label} contains an empty path segment"
        if seg in (".", ".."):
            return f"{label} contains illegal segment '{seg}'"
        if seg.endswith(".") or seg.endswith(" "):
            return f"{label} segment '{seg}' has trailing dot/space"
        if any(ch in INVALID_PATH_CHARS for ch in seg):
            return f"{label} segment '{seg}' contains illegal characters"
        low = seg.lower()
        if low in RESTRICTED_ARTIFACT_SEGMENTS:
            return f"{label} uses restricted directory segment '{seg}'"
        if low.endswith(".shlib"):
            return f"{label} uses restricted .shlib segment '{seg}'"
        if low.endswith(META_EXT):
            return f"{label} must not reference a .meta path"
    return None


def is_within(child: Path, parent: Path) -> bool:
    try:
        child.resolve().relative_to(parent.resolve())
        return True
    except ValueError:
        return False


# ---------------------------------------------------------------------------
# EditorProject.json identity policy loading (shared with check_assets.py)
# ---------------------------------------------------------------------------

def parse_json_with_duplicates(text: str) -> tuple[object, list[str]]:
    """Parse JSON while recording duplicate object keys (last value wins)."""
    duplicates: list[str] = []

    def hook(pairs: list[tuple[str, object]]) -> dict[str, object]:
        obj: dict[str, object] = {}
        for key, value in pairs:
            if key in obj:
                duplicates.append(key)
            obj[key] = value
        return obj

    doc = json.loads(text, object_pairs_hook=hook)
    return doc, duplicates


def looks_like_json_object(path: Path) -> bool:
    try:
        if path.stat().st_size > 16 * 1024 * 1024 or path.stat().st_size < 2:
            return False
        with path.open("rb") as f:
            head = f.read(16)
        if head.startswith(b"\xef\xbb\xbf"):
            head = head[3:]
        head = head.lstrip()
        return head.startswith(b"{")
    except OSError:
        return False


def load_identity_policy_details(project_root: Path) -> tuple[dict[str, tuple[str, str]], set[str], list[str]]:
    """Return (merged_policies, custom_declared_exts, errors)."""
    policies = dict(DEFAULT_IDENTITY_POLICIES)
    custom_declared: set[str] = set()
    errors: list[str] = []
    manifest_path = project_root / "EditorProject.json"
    if not manifest_path.is_file():
        return policies, custom_declared, errors
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    except Exception as exc:
        errors.append(f"E_INVALID_IDENTITY_POLICY: EditorProject.json is not valid JSON ({exc})")
        return policies, custom_declared, errors
    if not isinstance(manifest, dict):
        errors.append("E_INVALID_IDENTITY_POLICY: EditorProject.json root must be a JSON object")
        return policies, custom_declared, errors
    if "assetIdentityPolicies" not in manifest:
        return policies, custom_declared, errors

    raw_list = manifest["assetIdentityPolicies"]
    if not isinstance(raw_list, list):
        errors.append("E_INVALID_IDENTITY_POLICY: EditorProject.json 'assetIdentityPolicies' must be a JSON array")
        return policies, custom_declared, errors

    seen_custom: dict[str, tuple[str, str]] = {}
    for idx, entry in enumerate(raw_list):
        if not isinstance(entry, dict):
            errors.append(f"E_INVALID_IDENTITY_POLICY: assetIdentityPolicies[{idx}] must be an object")
            continue
        raw_ext = entry.get("extension")
        storage = entry.get("storage")
        target_root = entry.get("targetRoot")
        if not isinstance(raw_ext, str) or not raw_ext.strip():
            errors.append(f"E_INVALID_IDENTITY_POLICY: assetIdentityPolicies[{idx}] missing valid 'extension'")
            continue
        ext = raw_ext.strip().lower()
        if not ext.startswith(".") or len(ext) < 2 or any(ch in INVALID_EXT_CHARS for ch in ext) or ext == META_EXT:
            errors.append(f"E_INVALID_IDENTITY_POLICY: illegal extension '{raw_ext}'")
            continue
        if storage not in ("none", "embeddedHeader", "sidecarMeta"):
            errors.append(f"E_INVALID_IDENTITY_POLICY: extension '{ext}' has invalid storage={storage!r}")
            continue
        if target_root not in ("assets", "source"):
            errors.append(f"E_INVALID_IDENTITY_POLICY: extension '{ext}' has invalid targetRoot={target_root!r}")
            continue
        if storage == "sidecarMeta" and target_root != "source":
            errors.append(f"E_INVALID_IDENTITY_POLICY: extension '{ext}' cannot use sidecarMeta with targetRoot='assets'")
            continue
        if storage == "embeddedHeader" and target_root != "assets":
            errors.append(f"E_INVALID_IDENTITY_POLICY: extension '{ext}' cannot use embeddedHeader with targetRoot='source'")
            continue

        pair = (storage, target_root)
        if ext in DEFAULT_IDENTITY_POLICIES and DEFAULT_IDENTITY_POLICIES[ext] != pair:
            errors.append(
                f"E_INVALID_IDENTITY_POLICY: extension '{ext}' conflicts with built-in policy "
                f"{DEFAULT_IDENTITY_POLICIES[ext]} vs {pair}"
            )
            continue
        if ext in seen_custom and seen_custom[ext] != pair:
            errors.append(f"E_INVALID_IDENTITY_POLICY: duplicate conflicting custom policy for '{ext}'")
            continue
        seen_custom[ext] = pair
        policies[ext] = pair
        if ext not in DEFAULT_IDENTITY_POLICIES:
            custom_declared.add(ext)

    return policies, custom_declared, errors


def load_effective_identity_policies(project_root: Path) -> tuple[dict[str, tuple[str, str]], list[str]]:
    policies, _custom, errors = load_identity_policy_details(project_root)
    return policies, errors


# ---------------------------------------------------------------------------
# AssetArtifacts.json strict loading & validation
# ---------------------------------------------------------------------------

def allowed_artifact_product_exts(policies: dict[str, tuple[str, str]], custom_declared: set[str]) -> set[str]:
    allowed = set(BUILTIN_ARTIFACT_PRODUCT_EXTS)
    for ext in custom_declared:
        if policies.get(ext) == ("none", "assets"):
            allowed.add(ext)
    return allowed - FORBIDDEN_ARTIFACT_PRODUCT_EXTS


def load_artifact_manifest(
    project_root: Path,
    policies: dict[str, tuple[str, str]],
    custom_declared: set[str] | None = None,
) -> tuple[dict | None, list[str]]:
    """Strictly load & validate ``<project>/AssetArtifacts.json``.

    Returns ``(manifest, errors)``:
      - ``manifest`` is ``None`` when the file does not exist (``errors`` is empty).
      - otherwise ``manifest = {"entries": [...], "meta_guid_by_source": {source_lower: guid},
        "merged_source_lower": set(...)}`` where entries are fully validated & normalized.
    """
    manifest_path = project_root / MANIFEST_FILE_NAME
    if not os.path.lexists(str(manifest_path)):
        return None, []
    errors: list[str] = []
    if is_reparse_point(manifest_path):
        return None, [f"E_ARTIFACT_REPARSE_POINT: {MANIFEST_FILE_NAME} must not be a symlink/reparse point"]
    if not manifest_path.is_file():
        return None, [f"E_ARTIFACT_MANIFEST_INVALID: {MANIFEST_FILE_NAME} is not a regular file"]

    try:
        text = manifest_path.read_text(encoding="utf-8-sig")
    except OSError as exc:
        return None, [f"E_ARTIFACT_MANIFEST_INVALID: cannot read {MANIFEST_FILE_NAME} ({exc})"]
    try:
        doc, duplicates = parse_json_with_duplicates(text)
    except Exception as exc:
        return None, [f"E_ARTIFACT_MANIFEST_INVALID: {MANIFEST_FILE_NAME} is not valid JSON ({exc})"]
    if duplicates:
        errors.append(
            f"E_ARTIFACT_MANIFEST_INVALID: {MANIFEST_FILE_NAME} contains duplicate JSON key(s): "
            + ", ".join(sorted(set(duplicates)))
        )
    if not isinstance(doc, dict):
        return None, errors + [f"E_ARTIFACT_MANIFEST_INVALID: {MANIFEST_FILE_NAME} root must be a JSON object"]

    for key in doc:
        if key not in MANIFEST_ROOT_KEYS:
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {MANIFEST_FILE_NAME} has unknown root key '{key}'")
    version = doc.get("schemaVersion")
    if isinstance(version, bool) or not isinstance(version, int) or version != MANIFEST_SCHEMA_VERSION:
        errors.append(
            f"E_ARTIFACT_MANIFEST_INVALID: {MANIFEST_FILE_NAME} schemaVersion must be {MANIFEST_SCHEMA_VERSION}, got {version!r}"
        )
    raw_entries = doc.get("entries")
    if not isinstance(raw_entries, list):
        return None, errors + [f"E_ARTIFACT_MANIFEST_INVALID: {MANIFEST_FILE_NAME} 'entries' must be a JSON array"]

    source_root = project_root / "CAResources"
    asset_root = project_root / "CAAssets"
    for label, root in (("project root", project_root), ("CAResources", source_root), ("CAAssets", asset_root)):
        if os.path.lexists(str(root)) and is_reparse_point(root):
            errors.append(f"E_ARTIFACT_REPARSE_POINT: {label} must not be a symlink/reparse point")

    prod_exts = allowed_artifact_product_exts(policies, custom_declared or set())

    entries: list[dict] = []
    meta_guid_by_source: dict[str, str] = {}
    seen_product: dict[str, int] = {}
    seen_source_sub: dict[tuple[str, str], int] = {}
    seen_guid: dict[str, tuple[str, str, int]] = {}

    # Pre-index guid -> productSha256 for dependencyGuids extended importHash recomputation (sparse-checkout compatible).
    guid_to_product_sha: dict[str, str] = {}
    for raw in raw_entries:
        if isinstance(raw, dict):
            g = is_canonical_guid(raw.get("assetGuid"))
            ps = raw.get("productSha256")
            if g is not None and is_hex64(ps) and g not in guid_to_product_sha:
                guid_to_product_sha[g] = ps

    for idx, raw in enumerate(raw_entries):
        prefix = f"{MANIFEST_FILE_NAME} entries[{idx}]"
        if not isinstance(raw, dict):
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} must be an object")
            continue
        missing = [k for k in MANIFEST_ENTRY_KEYS if k not in raw]
        unknown = [k for k in raw if k not in MANIFEST_ALL_ENTRY_KEYS]
        if missing:
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} missing key(s): {', '.join(missing)}")
        if unknown:
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} unknown key(s): {', '.join(sorted(unknown))}")
        if missing:
            continue

        entry_ok = True
        guid = is_canonical_guid(raw.get("assetGuid"))
        if guid is None:
            errors.append(
                f"E_ARTIFACT_MANIFEST_INVALID: {prefix} assetGuid must be a canonical lowercase UUID, "
                f"got {raw.get('assetGuid')!r}"
            )
            entry_ok = False

        product_path = raw.get("productPath")
        source_path = raw.get("sourcePath")
        product_err = validate_relative_artifact_path(product_path, "productPath")
        if product_err is not None:
            errors.append(f"E_ARTIFACT_PATH_UNSAFE: {prefix} {product_err}")
            entry_ok = False
        source_err = validate_relative_artifact_path(source_path, "sourcePath")
        if source_err is not None:
            errors.append(f"E_ARTIFACT_PATH_UNSAFE: {prefix} {source_err}")
            entry_ok = False

        importer_id = raw.get("importerId")
        if (
            not isinstance(importer_id, str)
            or not importer_id.strip()
            or len(importer_id) > 128
            or "|" in importer_id
            or any(ord(ch) < 0x20 or ch.isspace() for ch in importer_id)
        ):
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} invalid importerId={importer_id!r}")
            entry_ok = False

        importer_version = raw.get("importerVersion")
        if isinstance(importer_version, bool) or not isinstance(importer_version, int) or importer_version < 1:
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} invalid importerVersion={importer_version!r}")
            entry_ok = False

        platform = raw.get("platform")
        if not is_platform(platform):
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} invalid platform={platform!r}")
            entry_ok = False

        source_sha = raw.get("sourceSha256")
        if not is_hex64(source_sha):
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} invalid sourceSha256={source_sha!r}")
            entry_ok = False
        meta_sha = raw.get("metaSha256")
        if not isinstance(meta_sha, str) or (meta_sha != "" and not is_hex64(meta_sha)):
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} invalid metaSha256={meta_sha!r}")
            entry_ok = False
        product_sha = raw.get("productSha256")
        if not is_hex64(product_sha):
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} invalid productSha256={product_sha!r}")
            entry_ok = False
        declared_import_hash = raw.get("importHash")
        if not is_hex64(declared_import_hash):
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} invalid importHash={declared_import_hash!r}")
            entry_ok = False

        size = raw.get("productSizeBytes")
        if isinstance(size, bool) or not isinstance(size, int) or size < 0:
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} invalid productSizeBytes={size!r}")
            entry_ok = False

        # Optional 1:N sub-asset fields
        sub_asset_key = raw.get("subAssetKey", "")
        if not isinstance(sub_asset_key, str) or any(ord(ch) < 0x20 or ord(ch) == 0x7F or ch == "|" for ch in sub_asset_key):
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} invalid subAssetKey={sub_asset_key!r}")
            entry_ok = False
            sub_asset_key = ""
        product_kind = raw.get("productKind", "")
        if not isinstance(product_kind, str):
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} invalid productKind={product_kind!r}")
            entry_ok = False
            product_kind = ""
        role = raw.get("role", "")
        if not isinstance(role, str) or (role not in ("", "primary", "sub")):
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} invalid role={role!r}")
            entry_ok = False
            role = ""
        import_settings_hash = raw.get("importSettingsHash", "")
        if not isinstance(import_settings_hash, str) or (import_settings_hash != "" and not is_hex64(import_settings_hash)):
            errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} invalid importSettingsHash={import_settings_hash!r}")
            entry_ok = False
            import_settings_hash = ""
        dep_guids: list[str] = []
        if "dependencyGuids" in raw:
            raw_deps = raw["dependencyGuids"]
            if not isinstance(raw_deps, list) or not all(isinstance(dg, str) and is_canonical_guid(dg) is not None for dg in raw_deps):
                errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} invalid dependencyGuids={raw_deps!r}")
                entry_ok = False
            else:
                dep_guids = list(raw_deps)
        ext_hashes: dict[str, str] = {}
        if "externalSourceHashes" in raw:
            raw_ext = raw["externalSourceHashes"]
            if not isinstance(raw_ext, dict):
                errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} externalSourceHashes must be an object")
                entry_ok = False
            else:
                for ek, ev in raw_ext.items():
                    ek_err = validate_relative_artifact_path(ek, "externalSourceHashes key")
                    if ek_err is not None:
                        errors.append(f"E_ARTIFACT_PATH_UNSAFE: {prefix} {ek_err}")
                        entry_ok = False
                    elif not is_hex64(ev):
                        errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {prefix} invalid externalSourceHashes['{ek}']")
                        entry_ok = False
                    else:
                        ext_hashes[ek] = ev

        # Deterministic importHash recomputation (C#/Python byte identical for both 1:1 v1 and 1:N v2).
        if entry_ok:
            resolved_dep_hashes = {dg: guid_to_product_sha.get(dg, "") for dg in dep_guids} if dep_guids else None
            expected_hash = compute_extended_import_hash(
                importer_id, importer_version, platform, source_sha, meta_sha,
                sub_asset_key, import_settings_hash, ext_hashes or None, resolved_dep_hashes
            )
            if declared_import_hash != expected_hash:
                errors.append(
                    f"E_ARTIFACT_HASH_MISMATCH: {prefix} {product_path} importHash={declared_import_hash} "
                    f"does not match deterministic recomputation {expected_hash}"
                )

        # Strict type ownership whitelist (source root + machine-product root only).
        if product_err is None and isinstance(product_path, str):
            ext = Path(product_path).suffix.lower()
            if ext in FORBIDDEN_ARTIFACT_PRODUCT_EXTS:
                errors.append(
                    f"E_ARTIFACT_OWNERSHIP: {prefix} productPath '{product_path}' is a forbidden native asset "
                    f"type '{ext}' (must never be a DDC hydration target)"
                )
            elif ext not in prod_exts:
                errors.append(
                    f"E_ARTIFACT_OWNERSHIP: {prefix} productPath '{product_path}' extension '{ext}' "
                    f"is not an allowed machine-import product"
                )
            else:
                pol = policies.get(ext)
                if pol != ("none", "assets"):
                    errors.append(
                        f"E_ARTIFACT_OWNERSHIP: {prefix} productPath '{product_path}' extension '{ext}' "
                        f"policy {pol} is not storage='none' + targetRoot='assets'"
                    )
        if source_err is None and isinstance(source_path, str):
            ext = Path(source_path).suffix.lower()
            if ext in FORBIDDEN_ARTIFACT_SOURCE_EXTS:
                errors.append(
                    f"E_ARTIFACT_OWNERSHIP: {prefix} sourcePath '{source_path}' must not be a code/shader/.meta file"
                )
            else:
                pol = policies.get(ext)
                if pol is None or pol[1] != "source":
                    errors.append(
                        f"E_ARTIFACT_OWNERSHIP: {prefix} sourcePath '{source_path}' extension '{ext}' "
                        f"must resolve to CAResources source files (policy={pol})"
                    )

        # Reparse-point guards on both declared paths.
        if source_err is None and isinstance(source_path, str) and os.path.lexists(str(source_root)):
            bad = find_reparse_component(source_root, source_path)
            if bad is not None:
                errors.append(f"E_ARTIFACT_REPARSE_POINT: {prefix} sourcePath crosses symlink/reparse point '{bad}'")
        if product_err is None and isinstance(product_path, str) and os.path.lexists(str(asset_root)):
            bad = find_reparse_component(asset_root, product_path)
            if bad is not None:
                errors.append(f"E_ARTIFACT_REPARSE_POINT: {prefix} productPath crosses symlink/reparse point '{bad}'")

        # Case-insensitive uniqueness within the manifest (Windows semantics).
        if product_err is None and isinstance(product_path, str):
            key = product_path.lower()
            if key in seen_product:
                errors.append(
                    f"E_ARTIFACT_DUPLICATE_PATH: {prefix} productPath '{product_path}' duplicates "
                    f"entries[{seen_product[key]}] (case-insensitive)"
                )
                entry_ok = False
            else:
                seen_product[key] = idx
        if source_err is None and isinstance(source_path, str):
            comp_key = (source_path.lower(), sub_asset_key.lower())
            if comp_key in seen_source_sub:
                errors.append(
                    f"E_ARTIFACT_DUPLICATE_PATH: {prefix} sourcePath '{source_path}' (subAssetKey='{sub_asset_key}') duplicates "
                    f"entries[{seen_source_sub[comp_key]}] (case-insensitive)"
                )
                entry_ok = False
            else:
                seen_source_sub[comp_key] = idx

        if guid is not None:
            if guid in seen_guid:
                prev_prod, prev_src, prev_idx = seen_guid[guid]
                if prev_prod.lower() != str(product_path or "").lower() or prev_src.lower() != str(source_path or "").lower():
                    errors.append(
                        f"E_DUPLICATE_GUID: AssetArtifacts.json {guid} declared by entries[{prev_idx}] "
                        f"({prev_prod}) and entries[{idx}] ({product_path})"
                    )
                    entry_ok = False
            else:
                seen_guid[guid] = (str(product_path or ""), str(source_path or ""), idx)

        # Sidecar .meta cross-check: 1:1 checks meta.guid; 1:N checks meta.subAssets[subAssetKey].
        if source_err is None and isinstance(source_path, str):
            meta_path = source_root / (source_path + META_EXT)
            if os.path.lexists(str(meta_path)):
                if is_reparse_point(meta_path):
                    errors.append(f"E_ARTIFACT_REPARSE_POINT: {prefix} .meta crosses symlink/reparse point")
                else:
                    meta_doc = None
                    meta_guid = None
                    try:
                        meta_doc = json.loads(meta_path.read_text(encoding="utf-8-sig"))
                        if isinstance(meta_doc, dict):
                            meta_guid = is_valid_uuid(meta_doc.get("guid"))
                    except Exception:
                        meta_guid = None
                    if meta_guid is None:
                        errors.append(
                            f"E_ARTIFACT_GUID_MISMATCH: CAResources/{source_path}{META_EXT} has an unreadable guid "
                            f"while AssetArtifacts.json declares {guid}"
                        )
                    elif not sub_asset_key:
                        if guid is not None and meta_guid != guid:
                            errors.append(
                                f"E_ARTIFACT_GUID_MISMATCH: CAResources/{source_path}{META_EXT} guid={meta_guid} "
                                f"conflicts with AssetArtifacts.json guid={guid} (entry {product_path})"
                            )
                        elif meta_guid is not None:
                            meta_guid_by_source[source_path.lower()] = meta_guid
                    else:
                        sub_map = meta_doc.get("subAssets") if isinstance(meta_doc, dict) else None
                        if isinstance(sub_map, dict) and sub_asset_key in sub_map:
                            sub_guid = is_valid_uuid(sub_map.get(sub_asset_key))
                            if sub_guid is None or (guid is not None and sub_guid != guid):
                                errors.append(
                                    f"E_ARTIFACT_GUID_MISMATCH: CAResources/{source_path}{META_EXT} subAssets['{sub_asset_key}']={sub_guid} "
                                    f"conflicts with AssetArtifacts.json guid={guid} (entry {product_path})"
                                )

        entry_dict = {
            "_ok": entry_ok,
            "assetGuid": guid,
            "productPath": product_path,
            "sourcePath": source_path,
            "importerId": importer_id,
            "importerVersion": importer_version if isinstance(importer_version, int) and not isinstance(importer_version, bool) else 0,
            "platform": platform if isinstance(platform, str) else "",
            "sourceSha256": source_sha if isinstance(source_sha, str) else "",
            "metaSha256": meta_sha if isinstance(meta_sha, str) else "",
            "importHash": declared_import_hash if isinstance(declared_import_hash, str) else "",
            "productSha256": product_sha if isinstance(product_sha, str) else "",
            "productSizeBytes": size if isinstance(size, int) and not isinstance(size, bool) else -1,
        }
        if sub_asset_key:
            entry_dict["subAssetKey"] = sub_asset_key
        if product_kind:
            entry_dict["productKind"] = product_kind
        if role:
            entry_dict["role"] = role
        if dep_guids:
            entry_dict["dependencyGuids"] = dep_guids
        if ext_hashes:
            entry_dict["externalSourceHashes"] = ext_hashes
        if import_settings_hash:
            entry_dict["importSettingsHash"] = import_settings_hash

        if entry_ok and isinstance(product_path, str):
            entries.append(entry_dict)
        elif guid is not None and isinstance(product_path, str) and isinstance(source_path, str):
            entries.append(entry_dict)

    # Strict UTF-8 code-point ordering of entries by productPath.
    ordered_paths = [str(e["productPath"]) for e in entries]
    sorted_paths = sorted(ordered_paths, key=utf8_sort_key)
    if ordered_paths != sorted_paths:
        for pos, (actual, expected) in enumerate(zip(ordered_paths, sorted_paths)):
            if actual != expected:
                errors.append(
                    f"E_ARTIFACT_MANIFEST_UNSORTED: entries must be sorted by productPath in UTF-8 code-point order "
                    f"(first mismatch at entries[{pos}]: got '{actual}', expected '{expected}')"
                )
                break

    return {
        "entries": entries,
        "meta_guid_by_source": meta_guid_by_source,
    }, errors


# ---------------------------------------------------------------------------
# EditorProject.json artifactCache config validation
# ---------------------------------------------------------------------------

def resolve_engine_sdk_roots(script_file: str | os.PathLike | None = None) -> list[Path]:
    roots: list[Path] = []
    env_sdk = os.environ.get("CASCADED_ENGINE_SDK", "").strip()
    if env_sdk:
        roots.append(Path(env_sdk).resolve())
    if script_file:
        parent = Path(script_file).resolve().parent.parent
        if (parent / "sdk-manifest.json").is_file():
            roots.append(parent)
    return roots


def _validate_cache_dir_value(
    project_root: Path,
    raw: object,
    key: str,
    sdk_roots: list[Path],
    allow_outside_project: bool = False,
) -> tuple[str | None, str | None]:
    code = CACHE_ERROR_CODE
    if not isinstance(raw, str) or not raw.strip():
        return None, f"{code}: {key} must be a non-empty string"
    value = raw.strip()
    if any(ord(ch) < 0x20 for ch in value):
        return None, f"{code}: {key} contains control characters"

    # Lexical reparse-point check BEFORE .resolve(), matching C# AssetArtifactPaths.HasReparsePointInPath.
    proj_rep = has_reparse_point_in_path(project_root)
    if proj_rep is not None:
        return None, f"{code}: project root or ancestor is a symlink/reparse point: {proj_rep}"

    raw_path = Path(value)
    is_abs = bool(raw_path.drive) or value.startswith(("/", "\\"))
    if not allow_outside_project and is_abs:
        return None, (
            f"{code}: {key}='{value}' must be a project-relative path inside .cascaded/ "
            f"(absolute paths escape the project root)"
        )

    project_abs = Path(os.path.abspath(str(project_root)))
    candidate_lexical = Path(os.path.abspath(str(raw_path if is_abs else (project_abs / raw_path))))
    cand_rep = has_reparse_point_in_path(candidate_lexical)
    if cand_rep is not None:
        return None, f"{code}: {key} path or ancestor is a symlink/reparse point: {cand_rep}"

    project_resolved = project_abs.resolve()
    resolved = candidate_lexical.resolve()
    for anc in (resolved, *resolved.parents):
        if os.path.lexists(str(anc)) and is_reparse_point(anc):
            return None, f"{code}: {key} path or ancestor is a symlink/reparse point: {anc}"

    # 1:1 parity with C# ArtifactCacheConfig.EnsureCacheDirectoryAllowed:
    # Reject project root / ancestors, CAResources, CAAssets, CAAssets.shader-manifests, obj, bin, *.shlib, SDK.
    if is_within(project_resolved, resolved):
        return None, f"{code}: {key}='{value}' must not point to the project root or an ancestor directory: {resolved}"
    for protected_rel in ("CAResources", "CAAssets", "CAAssets.shader-manifests", "obj", "bin"):
        protected = project_resolved / protected_rel
        if is_within(resolved, protected):
            return None, f"{code}: {key}='{value}' must not live inside {protected_rel}/"
    for part in resolved.parts:
        if part.lower().endswith(".shlib"):
            return None, f"{code}: {key}='{value}' must not live inside a *.shlib directory: {resolved}"
    for sdk_root in sdk_roots:
        if is_within(resolved, sdk_root):
            return None, f"{code}: {key}='{value}' must not live inside read-only Engine SDK '{sdk_root}'"

    # 1:1 parity with C# ArtifactCacheConfig.ValidateProjectLocalCacheDirectory:
    # EditorProject.json artifactCache.localDir must resolve strictly inside <project>/.cascaded/.
    if not allow_outside_project:
        if not is_within(resolved, project_resolved):
            return None, f"{code}: {key}='{value}' escapes the project root (resolved to '{resolved}')"
        cascaded_root = (project_resolved / ".cascaded").resolve()
        if not is_within(resolved, cascaded_root) or resolved == cascaded_root:
            return None, (
                f"{code}: {key}='{value}' must resolve inside <project>/.cascaded/ (resolved to '{resolved}')"
            )

    if os.path.lexists(str(resolved)) and not resolved.is_dir():
        return None, f"{code}: {key}='{value}' points to an existing file, not a directory"
    return str(resolved), None


def validate_cache_dir_choice(
    project_root: Path,
    raw: object,
    label: str = "cacheDir",
    *,
    script_file: str | os.PathLike | None = None,
    extra_protected_roots: list[Path] | None = None,
    allow_outside_project: bool = True,
) -> tuple[str | None, str | None]:
    """Public wrapper used by CLIs (sync-artifacts --cache-dir) sharing the config path guard."""
    sdk_roots = resolve_engine_sdk_roots(script_file)
    if extra_protected_roots:
        sdk_roots.extend(Path(p).resolve() for p in extra_protected_roots)
    return _validate_cache_dir_value(project_root, raw, label, sdk_roots, allow_outside_project=allow_outside_project)


def validate_cache_url_choice(raw: object, label: str = "remoteUrl") -> tuple[str | None, str | None]:
    if not isinstance(raw, str) or not raw.strip():
        return None, f"{CACHE_ERROR_CODE}: {label} must be a non-empty string"
    value = raw.strip()
    parsed = urlparse(value)
    if parsed.scheme.lower() not in ("http", "https") or not parsed.netloc:
        return None, f"{CACHE_ERROR_CODE}: {label} must be an http:// or https:// URL"
    if parsed.username is not None or parsed.password is not None:
        return None, (
            f"{CACHE_ERROR_CODE}: {label} must not embed plaintext credentials (use authTokenEnvVar)"
        )
    if parsed.query or parsed.fragment:
        return None, f"{CACHE_ERROR_CODE}: {label} must not carry a query/fragment"
    return value.rstrip("/"), None


def _collect_credential_key_paths(value: object, path: str, out: list[str]) -> None:
    if isinstance(value, dict):
        for k, v in value.items():
            if is_forbidden_credential_key(k):
                out.append(f"{path}.{k}")
            _collect_credential_key_paths(v, f"{path}.{k}", out)
    elif isinstance(value, list):
        for i, item in enumerate(value):
            _collect_credential_key_paths(item, f"{path}[{i}]", out)


def validate_artifact_cache_config(
    project_root: Path,
    *,
    script_file: str | os.PathLike | None = None,
    extra_protected_roots: list[Path] | None = None,
) -> tuple[dict, list[str]]:
    """Validate ``EditorProject.json``'s optional ``artifactCache`` section.

    1:1 aligned with Scripting.Managed.Assets.ArtifactCacheConfig:
      - plaintext credential keys (recursive, letters/digits normalized) -> E_INSECURE_CACHE_CONFIG;
      - cache dirs inside CAResources/CAAssets/SDK, localDir escaping project root, remoteUrl
        credentials/query, invalid authTokenEnvVar -> E_INSECURE_CACHE_CONFIG;
      - malformed JSON / non-object section / duplicate keys / wrong types -> E_ARTIFACT_CACHE_CONFIG;
      - unknown non-credential keys are tolerated for forward compatibility.
    Returns ``(config, errors)`` with project-resolved defaults:
      localDir, remoteDir, remoteUrl, readOnly, push, authTokenEnvVar
    """
    default_config = {
        "localDir": str((project_root / DEFAULT_LOCAL_CACHE_REL[0] / DEFAULT_LOCAL_CACHE_REL[1]).resolve()),
        "remoteDir": None,
        "remoteUrl": None,
        "readOnly": False,
        "push": False,
        "authTokenEnvVar": None,
    }
    errors: list[str] = []
    manifest_path = project_root / "EditorProject.json"
    if not os.path.lexists(str(manifest_path)):
        return default_config, errors
    if is_reparse_point(manifest_path):
        return default_config, [f"{CACHE_ERROR_CODE}: EditorProject.json must not be a symlink/reparse point"]
    if not manifest_path.is_file():
        return default_config, errors
    try:
        text = manifest_path.read_text(encoding="utf-8-sig")
        doc, duplicates = parse_json_with_duplicates(text)
    except Exception as exc:
        return default_config, [f"{CACHE_CONFIG_INVALID_CODE}: EditorProject.json is not valid JSON ({exc})"]
    if not isinstance(doc, dict):
        return default_config, errors
    if duplicates:
        for dup in sorted(set(duplicates)):
            errors.append(f"{CACHE_CONFIG_INVALID_CODE}: EditorProject.json contains duplicate JSON key '{dup}'")
    if CACHE_CONFIG_SECTION not in doc:
        return default_config, errors
    raw_cfg = doc[CACHE_CONFIG_SECTION]
    if not isinstance(raw_cfg, dict):
        errors.append(f"{CACHE_CONFIG_INVALID_CODE}: EditorProject.json '{CACHE_CONFIG_SECTION}' must be a JSON object")
        return default_config, errors

    credential_paths: list[str] = []
    _collect_credential_key_paths(raw_cfg, CACHE_CONFIG_SECTION, credential_paths)
    for cred_path in credential_paths:
        errors.append(
            f"{CACHE_ERROR_CODE}: {cred_path} is a plaintext credential key; "
            f"use artifactCache.authTokenEnvVar naming an environment variable instead"
        )

    config = dict(default_config)
    sdk_roots = resolve_engine_sdk_roots(script_file)
    if extra_protected_roots:
        sdk_roots.extend(Path(p).resolve() for p in extra_protected_roots)

    for key, value in raw_cfg.items():
        if key not in ALLOWED_CACHE_CONFIG_KEYS:
            continue  # unknown non-credential keys tolerated (forward compatibility, matches C#)
        if key in ("localDir", "remoteDir"):
            if not isinstance(value, str):
                errors.append(f"{CACHE_CONFIG_INVALID_CODE}: artifactCache.{key} must be a string")
                continue
            if not value.strip():
                continue  # empty string = unset (default localDir / no remoteDir)
            resolved, err = _validate_cache_dir_value(
                project_root,
                value,
                f"artifactCache.{key}",
                sdk_roots,
                allow_outside_project=(key == "remoteDir"),
            )
            if err is not None:
                errors.append(err)
            elif resolved is not None:
                config[key] = resolved
        elif key == "remoteUrl":
            if not isinstance(value, str):
                errors.append(f"{CACHE_CONFIG_INVALID_CODE}: artifactCache.remoteUrl must be a string")
                continue
            if not value.strip():
                config["remoteUrl"] = None
                continue
            checked, err = validate_cache_url_choice(value, "artifactCache.remoteUrl")
            if err is not None:
                errors.append(err)
            else:
                config["remoteUrl"] = checked
        elif key in ("readOnly", "push"):
            if not isinstance(value, bool):
                errors.append(f"{CACHE_CONFIG_INVALID_CODE}: artifactCache.{key} must be a JSON boolean")
                continue
            config[key] = value
        elif key == "authTokenEnvVar":
            if not isinstance(value, str):
                errors.append(f"{CACHE_CONFIG_INVALID_CODE}: artifactCache.authTokenEnvVar must be a string")
                continue
            trimmed = value.strip()
            if trimmed and not ENV_NAME_RE.match(trimmed):
                errors.append(
                    f"{CACHE_ERROR_CODE}: artifactCache.authTokenEnvVar must be an environment variable NAME "
                    f"(^[A-Za-z_][A-Za-z0-9_]*$), not a token value"
                )
                continue
            config["authTokenEnvVar"] = trimmed or None

    return config, errors
