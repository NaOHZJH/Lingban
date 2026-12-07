use std::fs;
use std::net::TcpListener;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU16, Ordering};
use std::sync::Mutex;
use std::time::Duration;

use serde::Serialize;
use tauri::{AppHandle, Emitter, Manager};
use tauri_plugin_shell::{
    process::{CommandChild, CommandEvent},
    ShellExt,
};

#[derive(Clone, Debug, Serialize)]
pub struct ServiceStatusSnapshot {
    pub state: String,
    pub port: Option<u16>,
    pub message: Option<String>,
}

impl Default for ServiceStatusSnapshot {
    fn default() -> Self {
        Self {
            state: "stopped".to_string(),
            port: None,
            message: None,
        }
    }
}

#[derive(Default)]
pub struct ServiceState {
    pub port: AtomicU16,
    pub status: Mutex<ServiceStatusSnapshot>,
    pub child: Mutex<Option<CommandChild>>,
    pub stopping: AtomicBool,
}

/// 用户数据目录（D1）：macOS 使用 ~/Library/Application Support/Lingban。
pub fn user_data_dir() -> PathBuf {
    #[cfg(target_os = "macos")]
    {
        let home = std::env::var_os("HOME").unwrap_or_default();
        return PathBuf::from(home).join("Library/Application Support/Lingban");
    }
    #[cfg(target_os = "windows")]
    {
        let local = std::env::var_os("LOCALAPPDATA").unwrap_or_default();
        return PathBuf::from(local).join("Lingban");
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        let home = std::env::var_os("HOME").unwrap_or_default();
        PathBuf::from(home).join(".local/share/Lingban")
    }
}

fn set_status(
    app: &AppHandle,
    state: &str,
    port: Option<u16>,
    message: Option<String>,
) {
    let snapshot = ServiceStatusSnapshot {
        state: state.to_string(),
        port,
        message,
    };
    {
        let service = app.state::<ServiceState>();
        if let Ok(mut status) = service.status.lock() {
            *status = snapshot.clone();
        }
    }
    let _ = app.emit("service-status", snapshot);
}

fn write_dev_config(path: &Path) -> std::io::Result<()> {
    fs::write(
        path,
        r#"[model]
base_url = "https://api.deepseek.com"
model = "deepseek-flash"
api_key = "mock-key"
timeout_seconds = 60
context_window = 32768
max_output_tokens = 1024

[logging]
level = "INFO"
"#,
    )
}

/// 启动 AI 服务 sidecar。失败时通过 service-status 事件报告，不阻塞 Tauri 启动。
pub fn start(app: AppHandle) {
    let service = app.state::<ServiceState>();
    if service.child.lock().map(|child| child.is_some()).unwrap_or(false) {
        return;
    }
    service.stopping.store(false, Ordering::SeqCst);
    set_status(&app, "starting", None, None);

    let data_dir = user_data_dir();
    if let Err(error) = fs::create_dir_all(&data_dir) {
        set_status(
            &app,
            "failed",
            None,
            Some(format!("无法创建数据目录 {}: {error}", data_dir.display())),
        );
        return;
    }

    let settings = data_dir.join("settings.conf");
    let (config, mock) = if settings.exists() {
        (settings, false)
    } else if cfg!(debug_assertions) {
        let dev_config = data_dir.join("dev-settings.conf");
        if let Err(error) = write_dev_config(&dev_config) {
            set_status(
                &app,
                "failed",
                None,
                Some(format!("无法写入开发配置 {}: {error}", dev_config.display())),
            );
            return;
        }
        (dev_config, true)
    } else {
        set_status(
            &app,
            "failed",
            None,
            Some(format!("缺少配置文件 {}", settings.display())),
        );
        return;
    };

    let listener = match TcpListener::bind("127.0.0.1:0") {
        Ok(listener) => listener,
        Err(error) => {
            set_status(&app, "failed", None, Some(format!("无法选择端口: {error}")));
            return;
        }
    };
    let port = match listener.local_addr() {
        Ok(address) => address.port(),
        Err(error) => {
            set_status(&app, "failed", None, Some(format!("无法读取端口: {error}")));
            return;
        }
    };
    drop(listener);

    let port_text = port.to_string();
    let config_text = config.to_string_lossy().to_string();
    let data_text = data_dir.to_string_lossy().to_string();

    let mut command = match app.shell().sidecar("ai_service") {
        Ok(command) => command,
        Err(error) => {
            set_status(&app, "failed", Some(port), Some(format!("sidecar 不可用: {error}")));
            return;
        }
    };
    command = command.args([
        "--port",
        port_text.as_str(),
        "--config",
        config_text.as_str(),
        "--data-dir",
        data_text.as_str(),
    ]);
    if mock {
        command = command.arg("--mock");
    }

    let (mut rx, child) = match command.spawn() {
        Ok(value) => value,
        Err(error) => {
            set_status(&app, "failed", Some(port), Some(format!("启动 sidecar 失败: {error}")));
            return;
        }
    };

    {
        let mut slot = match service.child.lock() {
            Ok(slot) => slot,
            Err(_) => {
                set_status(&app, "failed", Some(port), Some("sidecar 状态锁不可用".into()));
                return;
            }
        };
        *slot = Some(child);
    }
    service.port.store(port, Ordering::SeqCst);
    set_status(&app, "starting", Some(port), None);

    let event_app = app.clone();
    tauri::async_runtime::spawn(async move {
        while let Some(event) = rx.recv().await {
            match event {
                CommandEvent::Stdout(bytes) => {
                    eprintln!("[ai_service] {}", String::from_utf8_lossy(&bytes));
                }
                CommandEvent::Stderr(bytes) => {
                    eprintln!("[ai_service:err] {}", String::from_utf8_lossy(&bytes));
                }
                CommandEvent::Terminated(payload) => {
                    eprintln!("[ai_service] terminated: {payload:?}");
                    let service = event_app.state::<ServiceState>();
                    if let Ok(mut child) = service.child.lock() {
                        *child = None;
                    }
                    if !service.stopping.load(Ordering::SeqCst) {
                        set_status(
                            &event_app,
                            "stopped",
                            Some(port),
                            Some(format!("sidecar 已退出: {payload:?}")),
                        );
                    }
                    break;
                }
                CommandEvent::Error(error) => {
                    eprintln!("[ai_service:event] {error}");
                }
                _ => {}
            }
        }
    });

    let health_app = app.clone();
    std::thread::spawn(move || {
        let client = match reqwest::blocking::Client::builder()
            .timeout(Duration::from_millis(400))
            .build()
        {
            Ok(client) => client,
            Err(error) => {
                set_status(&health_app, "failed", Some(port), Some(format!("HTTP 客户端不可用: {error}")));
                return;
            }
        };
        let url = format!("http://127.0.0.1:{port}/health");
        for _ in 0..40 {
            if client
                .get(&url)
                .send()
                .map(|response| response.status().is_success())
                .unwrap_or(false)
            {
                if !health_app.state::<ServiceState>().stopping.load(Ordering::SeqCst) {
                    set_status(&health_app, "ready", Some(port), None);
                }
                return;
            }
            std::thread::sleep(Duration::from_millis(200));
        }
        set_status(
            &health_app,
            "failed",
            Some(port),
            Some("sidecar 健康检查超时".into()),
        );
    });
}

/// 应用真正退出时调用：先请求优雅关闭，再等待/强制结束 sidecar。
pub fn stop(app: &AppHandle) {
    let service = app.state::<ServiceState>();
    if service.stopping.swap(true, Ordering::SeqCst) {
        return;
    }

    let port = service.port.load(Ordering::SeqCst);
    if port != 0 {
        if let Ok(client) = reqwest::blocking::Client::builder()
            .timeout(Duration::from_secs(1))
            .build()
        {
            let _ = client
                .post(format!("http://127.0.0.1:{port}/shutdown"))
                .send();
        }
        std::thread::sleep(Duration::from_millis(1500));
    }

    if let Ok(mut child) = service.child.lock() {
        if let Some(child) = child.take() {
            let _ = child.kill();
        }
    }
    set_status(app, "stopped", if port == 0 { None } else { Some(port) }, None);
}

pub fn snapshot(app: &AppHandle) -> ServiceStatusSnapshot {
    app.state::<ServiceState>()
        .status
        .lock()
        .map(|status| status.clone())
        .unwrap_or_default()
}
