"""启动时读取并校验 TOML；错误和对象表示不包含密钥。"""
import math
import os
import tomllib
from dataclasses import dataclass, field
from pathlib import Path
from urllib.parse import urlsplit

from .paths import ServicePaths


class ConfigurationError(ValueError):
    """配置缺失、无效或目录不可写时抛出，消息已脱敏不含密钥。"""


@dataclass(frozen=True)
class ServiceConfig:
    """启动时集中读取的模型与日志配置；api_key 不参与 repr。"""

    base_url: str
    model: str
    api_key: str = field(repr=False)
    timeout_seconds: float = 60.0
    log_level: str = "INFO"
    context_window: int = 32_768
    max_output_tokens: int = 1_024
    character_card: Path | None = None


def load_config(
    paths: ServicePaths, character_card_override: Path | None = None
) -> ServiceConfig:
    def fail(message: str):
        raise ConfigurationError(f"配置文件 {paths.config}: {message}") from None

    try:
        with paths.config.open("rb") as stream:
            raw = tomllib.load(stream)
    except FileNotFoundError:
        fail("文件不存在，请参考 config.example.toml 创建配置")
    except tomllib.TOMLDecodeError:
        fail("TOML 语法错误，请检查配置文件")
    except OSError:
        fail("无法读取文件，请检查权限和路径")
    if set(raw) - {"model", "logging", "character"}:
        fail("存在未知的顶层字段")
    model = raw.get("model")
    logging = raw.get("logging", {})
    if not isinstance(model, dict) or not isinstance(logging, dict):
        fail("model 和 logging 必须为表")
    if set(model) - {
        "base_url",
        "model",
        "api_key",
        "api_key_env",
        "timeout_seconds",
        "context_window",
        "max_output_tokens",
    }:
        fail("model 存在未知字段")
    if set(logging) - {"level"}:
        fail("logging 存在未知字段")

    override = character_card_override
    if override is not None:
        candidate = Path(override)
        if not candidate.is_absolute():
            raise ConfigurationError(f"--character-card 必须为绝对路径：{candidate}")
        try:
            override = candidate.resolve()
        except (OSError, RuntimeError, ValueError):
            raise ConfigurationError(f"--character-card 路径无效：{candidate}") from None
        if not override.is_file():
            raise ConfigurationError(f"--character-card 指向的文件不存在：{candidate}")

    configured_card = None
    character = raw.get("character")
    if character is not None:
        if not isinstance(character, dict):
            fail("character 必须为表")
        if set(character) - {"card"}:
            fail("character 存在未知字段")
        raw_card = character.get("card")
        if not isinstance(raw_card, str) or not raw_card.strip():
            fail("character.card 必须为非空字符串")
        candidate = Path(raw_card)
        if not candidate.is_absolute():
            candidate = paths.config.parent / candidate
        try:
            configured_card = candidate.resolve()
        except (OSError, RuntimeError, ValueError):
            fail("character.card 路径无效")
        # 命令行覆盖优先；被覆盖的配置卡只校验结构，不要求存在/可读。
        if override is None and not configured_card.is_file():
            fail("character.card 指向的文件不存在")

    effective_card = override if override is not None else configured_card

    def required_string(table, key, section):
        value = table.get(key)
        if not isinstance(value, str) or not value.strip():
            fail(f"{section}.{key} 必须为非空字符串")
        return value.strip()

    base_url = required_string(model, "base_url", "model")
    try:
        url = urlsplit(base_url)
        valid_url = url.scheme in {"http", "https"} and bool(url.hostname) and not url.username and not url.password
        _ = url.port
    except ValueError:
        valid_url = False
    if not valid_url:
        fail("model.base_url 必须为不含凭据的 HTTP(S) URL")
    name = required_string(model, "model", "model")
    if ("api_key" in model) == ("api_key_env" in model):
        fail("model.api_key 与 model.api_key_env 必须且只能填写一项")
    if "api_key" in model:
        key = required_string(model, "api_key", "model")
    else:
        variable = required_string(model, "api_key_env", "model")
        key = os.environ.get(variable, "").strip()
        if not key:
            fail("model.api_key_env 指定的环境变量缺失或为空")
    timeout = model.get("timeout_seconds", 60.0)
    if isinstance(timeout, bool) or not isinstance(timeout, (int, float)) or not math.isfinite(timeout) or timeout <= 0:
        fail("model.timeout_seconds 必须为有限正数")

    def required_int(table, key, default, minimum):
        value = table.get(key, default)
        if isinstance(value, bool) or not isinstance(value, int) or value < minimum:
            fail(f"model.{key} 必须为不小于 {minimum} 的整数")
        return value

    context_window = required_int(model, "context_window", 32_768, 4_096)
    max_output_tokens = required_int(model, "max_output_tokens", 1_024, 1)
    if context_window - max_output_tokens < 1_536:
        fail("model.context_window 比 model.max_output_tokens 至少大 1536，以保留输入预算")
    level = logging.get("level", "INFO")
    if not isinstance(level, str) or level not in {"DEBUG", "INFO", "WARNING", "ERROR", "CRITICAL"}:
        fail("logging.level 无效")
    return ServiceConfig(
        base_url=base_url,
        model=name,
        api_key=key,
        timeout_seconds=float(timeout),
        log_level=level,
        context_window=context_window,
        max_output_tokens=max_output_tokens,
        character_card=effective_card,
    )


def prepare_directories(paths: ServicePaths) -> None:
    """创建日志与数据目录并检查可写性。"""
    import tempfile
    for directory in (paths.logs, paths.data):
        try:
            directory.mkdir(parents=True, exist_ok=True)
            with tempfile.TemporaryFile(dir=directory):
                pass
        except OSError:
            raise ConfigurationError(f"目录不可写或无法创建：{directory}") from None
