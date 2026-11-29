"""集中管理用户路径和只读资源路径。"""
from dataclasses import dataclass
from pathlib import Path

from platformdirs import user_data_path


@dataclass(frozen=True)
class ServicePaths:
    config: Path
    root: Path
    logs: Path
    data: Path
    resources: Path


def resolve_paths(config: Path | None = None, data_dir: Path | None = None) -> ServicePaths:
    for name, path in (("--config", config), ("--data-dir", data_dir)):
        if path is not None and not path.is_absolute():
            raise ValueError(f"{name} 必须为绝对路径")
    root = data_dir if data_dir is not None else user_data_path("DesktopPet", appauthor=False)
    return ServicePaths(
        config if config is not None else root / "config.toml",
        root, root / "logs", root / "data",
        Path(__file__).resolve().parent / "resources",
    )
