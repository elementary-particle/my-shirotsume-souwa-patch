from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
TOOLS_ROOT = ROOT / "shirotsume_tools-0.1.2"
if str(TOOLS_ROOT) not in sys.path:
    sys.path.insert(0, str(TOOLS_ROOT))

from shirotsume_tools.translate_agent import translate_scripts  # noqa: E402


def load_dotenv(path: Path) -> None:
    if not path.exists():
        return
    for raw_line in path.read_text(encoding="utf-8-sig").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        name, value = line.split("=", 1)
        name = name.strip()
        value = value.strip().strip('"').strip("'")
        os.environ.setdefault(name, value)


def is_adult_script(path: Path) -> bool:
    return re.search(r"H", path.name) is not None


def script_files(script_dir: Path, include_adult: bool) -> list[Path]:
    files = sorted(path for path in script_dir.rglob("*.txt") if path.is_file())
    if include_adult:
        return files
    return [path for path in files if not is_adult_script(path)]


def copy_single_script(source_root: Path, source: Path, work_root: Path) -> Path:
    relative = source.relative_to(source_root)
    single_root = work_root / relative.with_suffix("").as_posix().replace("/", "__")
    if single_root.exists():
        shutil.rmtree(single_root)
    target = single_root / relative
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, target)
    return single_root


def stage_patch_files() -> None:
    subprocess.run(
        [
            "powershell",
            "-NoProfile",
            "-ExecutionPolicy",
            "Bypass",
            "-File",
            str(ROOT / "launch_patched_game.ps1"),
            "-NoLaunch",
        ],
        cwd=ROOT,
        check=True,
    )


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Translate Shirotsume scripts one file at a time, skipping adult-content H scripts by default."
    )
    parser.add_argument("--script-dir", type=Path, default=ROOT / "S", help="Extracted script directory")
    parser.add_argument("--model", default="qwen/qwen3.7-plus", help="OpenAI/OpenRouter model ID")
    parser.add_argument("--api-base-url", default="https://openrouter.ai/api/v1", help="OpenAI-compatible API base URL")
    parser.add_argument("--prompt-language", default="zh", choices=["en", "zh"], help="System prompt language")
    parser.add_argument("--batch-size", type=int, default=30, help="Text spans per API request within one file")
    parser.add_argument("--max-source-chars", type=int, default=6000, help="Maximum source characters per API request")
    parser.add_argument("--translations-dir", type=Path, default=ROOT / "translation_patch" / "translations")
    parser.add_argument("--patched-dir", type=Path, default=ROOT / "translation_patch" / "scripts" / "S")
    parser.add_argument("--memory", type=Path, default=ROOT / "translation_patch" / "translation_memory.json")
    parser.add_argument("--charmap", type=Path, default=ROOT / "translation_patch" / "scripts" / "shiro_patch_charmap.json")
    parser.add_argument("--work-dir", type=Path, default=ROOT / "translation_patch" / "translate_one_by_one_work")
    parser.add_argument("--include-adult", action="store_true", help="Include H/adult-content script files")
    parser.add_argument("--force", action="store_true", help="Retranslate files even if patched output already exists")
    parser.add_argument("--dry-run", action="store_true", help="List queued files without calling the API")
    parser.add_argument("--max-files", type=int, default=None, help="Translate at most this many queued files")
    parser.add_argument("--start-at", default=None, help="Skip files before this filename")
    parser.add_argument("--stage-after-each", action="store_true", help="Copy patch data to the game directory after each file")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    load_dotenv(ROOT / ".env")
    if "OPENAI_API_KEY" not in os.environ and "OPENROUTER_API_KEY" in os.environ:
        os.environ["OPENAI_API_KEY"] = os.environ["OPENROUTER_API_KEY"]
    if "OPENAI_API_KEY" not in os.environ and not args.dry_run:
        print("OPENAI_API_KEY or OPENROUTER_API_KEY is required in the environment or .env", file=sys.stderr)
        return 1

    source_root = args.script_dir.resolve()
    files = script_files(source_root, args.include_adult)
    skipped_adult = len(list(source_root.rglob("*.txt"))) - len(files)
    if args.start_at:
        files = [path for path in files if path.name >= args.start_at]
    if args.max_files is not None:
        files = files[: args.max_files]

    args.translations_dir.mkdir(parents=True, exist_ok=True)
    args.patched_dir.mkdir(parents=True, exist_ok=True)
    args.work_dir.mkdir(parents=True, exist_ok=True)

    print(f"scripts queued: {len(files)}")
    print(f"adult scripts skipped: {skipped_adult}")
    print(f"model: {args.model}")
    print(f"prompt language: {args.prompt_language}")
    print(f"patched output: {args.patched_dir}")

    failures: list[str] = []
    for index, source in enumerate(files, start=1):
        relative = source.relative_to(source_root)
        out_path = args.patched_dir / relative
        if out_path.exists() and not args.force:
            print(f"[{index}/{len(files)}] skip existing {relative}")
            continue
        print(f"[{index}/{len(files)}] translate {relative}")
        if args.dry_run:
            continue

        single_root = copy_single_script(source_root, source, args.work_dir)
        try:
            translate_scripts(
                single_root,
                args.translations_dir,
                patched_dir=args.patched_dir,
                mapping_path=args.charmap,
                model=args.model,
                target_language="Simplified Chinese",
                batch_size=args.batch_size,
                max_source_chars=args.max_source_chars,
                memory_path=args.memory,
                api_base_url=args.api_base_url,
                prompt_language=args.prompt_language,
            )
            if args.stage_after_each:
                stage_patch_files()
        except Exception as exc:
            failures.append(str(relative))
            print(f"failed {relative}: {exc}", file=sys.stderr)

    if failures:
        print("failed files:", file=sys.stderr)
        for failure in failures:
            print(f"  {failure}", file=sys.stderr)
        return 1
    print("done")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
