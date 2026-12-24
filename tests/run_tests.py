#!/usr/bin/env python3
"""
Google Drive Cloud Save Suite (gdrive-sync)
Unified Quality Gate Runner:
  Stage 1: Strict C++20 Syntax Check (-Wall -Wextra -Wpedantic -Wconversion -Wshadow -fno-rtti -fno-exceptions -Werror)
  Stage 2: Catch2 C++20 Unit Suites (0 warnings, -fno-rtti -fno-exceptions -Werror)
  Stage 3: Pytest Integration & Mock HTTP Suite
"""

import os
import shutil
import subprocess
import sys
import tempfile
import time
from typing import List, Optional, Tuple

STRICT_CXX_FLAGS = [
    "-std=gnu++20",
    "-Wall",
    "-Wextra",
    "-Wpedantic",
    "-Wconversion",
    "-Wshadow",
    "-fno-rtti",
    "-fno-exceptions",
    "-Werror",
    "-Werror=format-truncation",
    "-Werror=unused-result",
]


def print_banner() -> None:
    print("=" * 80)
    print("  GOOGLE DRIVE CLOUD SAVE SUITE (gdrive-sync) - UNIFIED QUALITY GATE")
    print("=" * 80)


def probe_system_header(cxx: str, header_name: str) -> bool:
    """Verifica se um header de sistema (<curl/curl.h> ou <zlib.h>) existe no compilador."""
    probe_code = f"#include <{header_name}>\nint main() {{ return 0; }}\n"
    try:
        res = subprocess.run(
            [cxx, "-x", "c++", "-E", "-"],
            input=probe_code.encode("utf-8"),
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=10,
        )
        return res.returncode == 0
    except Exception:
        return False


def find_windows_zlib_dll(cxx: str) -> Optional[str]:
    cxx_path = shutil.which(cxx) or cxx
    bin_dir = os.path.dirname(os.path.abspath(cxx_path))
    candidate = os.path.join(bin_dir, "zlib1.dll")
    if os.path.isfile(candidate):
        return candidate
    return None


def collect_src_cpp_files(src_dir: str) -> List[str]:
    cpp_files: List[str] = []
    for root, _, files in os.walk(src_dir):
        for fname in sorted(files):
            if fname.endswith(".cpp"):
                cpp_files.append(os.path.join(root, fname))
    return sorted(cpp_files)


def build_common_include_and_link_args(
    cxx: str,
    repo_root: str,
    need_zlib_link: bool,
) -> Tuple[List[str], List[str]]:
    stubs_dir = os.path.join(repo_root, "tests", "stubs")
    inc_args: List[str] = []
    link_args: List[str] = []

    has_sys_curl = probe_system_header(cxx, "curl/curl.h")
    if not has_sys_curl:
        inc_args.extend([f"-I{os.path.join(stubs_dir, 'curl_stub')}", "-DHAS_LIBCURL_HEADER=1"])

    has_sys_zlib = probe_system_header(cxx, "zlib.h")
    if not has_sys_zlib:
        inc_args.append(f"-I{os.path.join(stubs_dir, 'zlib_win')}")

    if need_zlib_link:
        if has_sys_zlib:
            link_args.append("-lz")
        else:
            dll = find_windows_zlib_dll(cxx)
            if not dll:
                raise RuntimeError("zlib1.dll nao encontrada ao lado de g++ no Windows.")
            link_args.append(dll)
        if has_sys_curl:
            link_args.append("-lcurl")
        # No Windows, embute a libstdc++: test_memory.cpp troca o operator new do programa inteiro
        link_args.append("-pthread" if os.name != "nt" else "-static")

    return inc_args, link_args


def run_stage1_strict_syntax(cxx: str, repo_root: str) -> bool:
    print("\n>>> [ESTAGIO 1] Checagem Estrita C++20 em todo src/ (-Werror)...")
    src_dir = os.path.join(repo_root, "src")
    cpp_files = collect_src_cpp_files(src_dir)
    if not cpp_files:
        print("  [ERRO] Nenhum arquivo .cpp encontrado em src/.")
        return False

    extra_inc, _ = build_common_include_and_link_args(cxx, repo_root, need_zlib_link=False)

    cmd = [
        cxx,
        *STRICT_CXX_FLAGS,
        "-O2",
        f"-I{src_dir}",
        *extra_inc,
        "-fsyntax-only",
        *cpp_files,
    ]

    print(f"  Verificando {len(cpp_files)} arquivos em src/ com {os.path.basename(cxx)}...")
    res = subprocess.run(cmd, cwd=repo_root)
    if res.returncode != 0:
        print("  [ERRO] Falha ou warning detectado no Estagio 1 (Strict C++20).")
        return False

    print(f"  [OK] {len(cpp_files)} arquivos aprovados com 0 erros e 0 warnings.")
    return True


def run_catch2_target(
    cxx: str,
    repo_root: str,
    name: str,
    sources: List[str],
    extra_inc: List[str],
    link_args: List[str],
    defines: Optional[List[str]] = None,
) -> bool:
    unit_dir = os.path.join(repo_root, "tests", "unit")
    src_dir = os.path.join(repo_root, "src")
    stubs_dir = os.path.join(repo_root, "tests", "stubs")

    tmp_dir = tempfile.mkdtemp(prefix=f"gdrive_ut_{name}_")
    exe_name = f"{name}.exe" if os.name == "nt" else name
    target_exe = os.path.join(tmp_dir, exe_name)

    cmd = [
        cxx,
        *STRICT_CXX_FLAGS,
        "-O2",
        *(defines or []),
        f"-I{src_dir}",
        f"-I{unit_dir}",
        f"-I{stubs_dir}",
        *extra_inc,
        *sources,
        *link_args,
        "-o",
        target_exe,
    ]

    try:
        print(f"  Compilando alvo Catch2 [{name}]...")
        comp = subprocess.run(cmd, cwd=repo_root)
        if comp.returncode != 0:
            print(f"  [ERRO] Falha ao compilar alvo [{name}].")
            return False

        print(f"  Executando alvo Catch2 [{name}]...")
        env = os.environ.copy()
        if os.name == "nt":
            cxx_bin = os.path.dirname(os.path.abspath(shutil.which(cxx) or cxx))
            env["PATH"] = cxx_bin + os.pathsep + env.get("PATH", "")

        run_res = subprocess.run([target_exe], cwd=repo_root, env=env)
        return run_res.returncode == 0
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)
        for leftover in ("tests_tmp_zip", "tests_tmp_rollback", "tests_tmp_updater", "tests_tmp_safety", "tests_tmp_sync", "tests_tmp_resumable", "tests_tmp_sync_crc", "tests_tmp_sync_manifest", "tests_tmp_stage1_zip", "tests_tmp_stage1_manifest", "tests_tmp_stage3", "tests_tmp_optimizations", "tests_tmp_zipslip", "tests_tmp_tls", "tests_tmp_savefs", "tests_tmp_engine", "tests_tmp_ui"):
            for base in (repo_root, unit_dir):
                p = os.path.join(base, leftover)
                if os.path.exists(p):
                    shutil.rmtree(p, ignore_errors=True)


def run_stage2_unit_tests(cxx: str, repo_root: str) -> bool:
    print("\n>>> [ESTAGIO 2] Compilando e Executando Suites Unitarias Catch2 (C++20 -Werror)...")
    unit_dir = os.path.join(repo_root, "tests", "unit")
    src_dir = os.path.join(repo_root, "src")

    extra_inc, link_args = build_common_include_and_link_args(cxx, repo_root, need_zlib_link=True)

    core_sources = [
        os.path.join(unit_dir, "test_main.cpp"),
        os.path.join(unit_dir, "test_timestamp.cpp"),
        os.path.join(unit_dir, "test_crc32_zip.cpp"),
        os.path.join(unit_dir, "test_rollback.cpp"),
        os.path.join(unit_dir, "test_updater.cpp"),
        os.path.join(unit_dir, "test_safety_guards.cpp"),
        os.path.join(unit_dir, "test_resumable_upload.cpp"),
        os.path.join(unit_dir, "test_sync_intelligence.cpp"),
        os.path.join(unit_dir, "test_stage1_dedup_integrity.cpp"),
        os.path.join(unit_dir, "test_stage2_retention.cpp"),
        os.path.join(unit_dir, "test_stage3_title_resolver.cpp"),
        os.path.join(unit_dir, "test_optimizations.cpp"),
        os.path.join(unit_dir, "test_zip_slip.cpp"),
        os.path.join(unit_dir, "test_tls_security.cpp"),
        os.path.join(unit_dir, "test_save_fs.cpp"),
        os.path.join(unit_dir, "test_memory.cpp"),
        os.path.join(unit_dir, "test_engine_restore.cpp"),
        os.path.join(unit_dir, "test_engine_backup.cpp"),
        os.path.join(unit_dir, "test_config_oauth.cpp"),
        os.path.join(src_dir, "core", "safety_guards.cpp"),
        os.path.join(src_dir, "core", "sync_engine.cpp"),
        os.path.join(src_dir, "core", "sync_intelligence.cpp"),
        os.path.join(src_dir, "storage", "save_fs.cpp"),
        os.path.join(src_dir, "storage", "save_manager.cpp"),
        os.path.join(src_dir, "storage", "sha256.cpp"),
        os.path.join(src_dir, "storage", "space_guard.cpp"),
        os.path.join(src_dir, "storage", "sync_manifest.cpp"),
        os.path.join(src_dir, "storage", "zip_util.cpp"),
        os.path.join(src_dir, "network", "curl_session.cpp"),
        os.path.join(src_dir, "network", "drive_client.cpp"),
        os.path.join(src_dir, "network", "http_transport.cpp"),
        os.path.join(src_dir, "network", "oauth_manager.cpp"),
        os.path.join(src_dir, "network", "resumable_upload.cpp"),
        os.path.join(src_dir, "network", "updater.cpp"),
        os.path.join(src_dir, "ui", "font_renderer.cpp"),
        os.path.join(src_dir, "utils", "atomic_file.cpp"),
        os.path.join(src_dir, "utils", "json.cpp"),
        os.path.join(src_dir, "utils", "time_util.cpp"),
        os.path.join(src_dir, "utils", "title_resolver.cpp"),
        os.path.join(src_dir, "utils", "log.cpp"),
    ]

    # A suíte da interface usa o app inteiro; só o atualizador e as capas são simulados
    ui_only_stubs = {"updater.cpp", "texture_cache.cpp", "main.cpp"}
    ui_cache_sources = [
        os.path.join(unit_dir, "test_main.cpp"),
        os.path.join(unit_dir, "test_ui_static_cache.cpp"),
        *[f for f in collect_src_cpp_files(src_dir) if os.path.basename(f) not in ui_only_stubs],
    ]

    targets: List[Tuple[str, List[str], List[str]]] = [
        ("unit_core", core_sources, ["-DUPDATER_NO_CURL"]),
        ("unit_ui_cache", ui_cache_sources, ["-DUPDATER_NO_CURL"]),
    ]

    for name, sources, defines in targets:
        if not run_catch2_target(cxx, repo_root, name, sources, extra_inc, link_args, defines):
            return False

    return True


def run_stage3_pytest(repo_root: str) -> bool:
    print("\n>>> [ESTAGIO 3] Executando Pytest (Servidor Mock Drive v3, Integracao & DR)...")
    cmd = [sys.executable, "-m", "pytest", "tests/integration", "-v", "--tb=short"]
    res = subprocess.run(cmd, cwd=repo_root)
    return res.returncode == 0


def main() -> int:
    start_time = time.time()
    print_banner()

    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    cxx = shutil.which("g++") or shutil.which("clang++")
    if not cxx:
        print("  [ERRO] Compilador C++ (g++/clang++) nao encontrado no PATH.")
        return 1

    stage1_ok = run_stage1_strict_syntax(cxx, repo_root)
    if not stage1_ok:
        print("\n[QUALITY GATE ABORTADO] Corrija os erros/warnings do Estagio 1.")
        return 1

    stage2_ok = run_stage2_unit_tests(cxx, repo_root)
    stage3_ok = run_stage3_pytest(repo_root)

    elapsed = time.time() - start_time
    print("\n" + "=" * 80)
    print(f"  RELATORIO FINAL DE QA - Tempo total: {elapsed:.2f}s")
    print("=" * 80)
    print(f"  Estagio 1 (Syntax C++20 Estrito)  : {'[APROVADO]' if stage1_ok else '[FALHOU]'}")
    print(f"  Estagio 2 (Unit C++20 Catch2)     : {'[APROVADO]' if stage2_ok else '[FALHOU]'}")
    print(f"  Estagio 3 (Mock Drive & Pytest)   : {'[APROVADO]' if stage3_ok else '[FALHOU]'}")
    print("=" * 80)

    if stage1_ok and stage2_ok and stage3_ok:
        print("  STATUS GERAL: SUITE VALIDADA COM SUCESSO (100% PASS / 0 WARNINGS)\n")
        return 0

    print("  STATUS GERAL: FALHAS DETECTADAS NA EXECUCAO\n")
    return 1


if __name__ == "__main__":
    sys.exit(main())
