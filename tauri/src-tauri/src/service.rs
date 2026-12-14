use std::fs;
use std::net::TcpListener;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::{Mutex, mpsc};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use process_wrap::std::{ChildWrapper, CommandWrap, KillOnDrop};
use reqwest::blocking::Client;
use serde::Serialize;
use tauri::{AppHandle, Emitter, Manager};
use tauri_plugin_shell::ShellExt;

const START_TIMEOUT: Duration = Duration::from_secs(20);
const STOP_TIMEOUT: Duration = Duration::from_secs(5);
const POLL: Duration = Duration::from_millis(200);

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
    status: Mutex<ServiceStatusSnapshot>,
    worker: Mutex<Option<Worker>>,
}

struct Worker {
    stop: mpsc::Sender<Instant>,
    thread: JoinHandle<()>,
}

/// 用户数据目录（D1）：macOS 使用 ~/Library/Application Support/Lingban。
pub fn user_data_dir() -> PathBuf {
    #[cfg(target_os = "macos")]
    {
        let home = std::env::var_os("HOME").unwrap_or_default();
        PathBuf::from(home).join("Library/Application Support/Lingban")
    }
    #[cfg(target_os = "windows")]
    {
        let local = std::env::var_os("LOCALAPPDATA").unwrap_or_default();
        PathBuf::from(local).join("Lingban")
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        let home = std::env::var_os("HOME").unwrap_or_default();
        PathBuf::from(home).join(".local/share/Lingban")
    }
}

fn set_status(app: &AppHandle, state: &str, port: Option<u16>, message: Option<String>) {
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

// 仅 tauri dev 使用当前检出目录，打包构建（包括 --debug）不依赖开发机。
#[cfg(all(dev, debug_assertions))]
fn source_command(root: &Path) -> Option<Command> {
    let python = root.join(if cfg!(windows) {
        ".venv/Scripts/python.exe"
    } else {
        ".venv/bin/python"
    });
    let src = root.join("src");
    if !python.is_file() || !src.join("ai_service/__main__.py").is_file() {
        return None;
    }
    let mut command = Command::new(python);
    // 忽略外部 PYTHONPATH 和用户 site-packages，优先导入本次检出的源码。
    command
        .current_dir(src)
        .args(["-E", "-s", "-m", "ai_service"]);
    Some(command)
}

fn launcher(app: &AppHandle) -> Result<Command, String> {
    #[cfg(all(dev, debug_assertions))]
    if std::env::var("LINGBAN_DEV_SIDECAR").as_deref() != Ok("packaged") {
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        if let Some(command) = source_command(&root) {
            eprintln!("[ai_service] 开发模式：使用 .venv 和本地源码");
            return Ok(command);
        }
        eprintln!("[ai_service] 缺少项目虚拟环境或源码，使用单文件 sidecar");
    }
    app.shell()
        .sidecar("ai_service")
        .map(Into::into)
        .map_err(|e| format!("sidecar 不可用: {e}"))
}

fn service_command(app: &AppHandle) -> Result<Command, String> {
    let data_dir = user_data_dir();
    fs::create_dir_all(&data_dir).map_err(|e| format!("无法创建数据目录: {e}"))?;
    let settings = data_dir.join("settings.conf");
    let (config, mock) = if settings.exists() {
        (settings, false)
    } else if cfg!(debug_assertions) {
        let dev = data_dir.join("dev-settings.conf");
        write_dev_config(&dev).map_err(|e| format!("无法写入开发配置: {e}"))?;
        (dev, true)
    } else {
        return Err("缺少 settings.conf".into());
    };

    let mut command = launcher(app)?;
    command
        .arg("--config")
        .arg(config)
        .arg("--data-dir")
        .arg(data_dir);
    if mock {
        command.arg("--mock");
    }
    command
        .stdin(Stdio::null())
        .stdout(Stdio::inherit())
        .stderr(Stdio::inherit());
    Ok(command)
}

fn spawn(app: &AppHandle) -> Result<(Box<dyn ChildWrapper>, u16), String> {
    let mut command = service_command(app)?;
    let listener = TcpListener::bind("127.0.0.1:0").map_err(|e| format!("无法选择端口: {e}"))?;
    let port = listener
        .local_addr()
        .map_err(|e| format!("无法读取端口: {e}"))?
        .port();
    command.arg("--port").arg(port.to_string());

    // PyInstaller 单文件引导进程还会拉起 Python 子进程，必须一起托管。
    let mut group = CommandWrap::from(command);
    #[cfg(windows)]
    {
        use process_wrap::std::{CreationFlags, JobObject};
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        group.wrap(CreationFlags(CREATE_NO_WINDOW)).wrap(JobObject);
    }
    #[cfg(unix)]
    group.wrap(process_wrap::std::ProcessGroup::leader());
    // Windows 上同时启用 JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE，父进程崩溃也能回收。
    group.wrap(KillOnDrop);
    drop(listener);
    let child = group
        .spawn()
        .map_err(|e| format!("启动 sidecar 失败: {e}"))?;
    Ok((child, port))
}

fn shutdown(client: &Client, child: &mut dyn ChildWrapper, port: u16, deadline: Instant) {
    let url = format!("http://127.0.0.1:{port}/shutdown");
    let mut accepted = false;
    while Instant::now() < deadline {
        match child.try_wait() {
            Ok(Some(_)) => return,
            Ok(None) => {}
            Err(_) => break,
        }
        // 窗口可能在服务开始监听前关闭，收到成功响应后只等待进程退出。
        if !accepted {
            let remaining = deadline.saturating_duration_since(Instant::now());
            accepted = client
                .post(&url)
                .timeout(remaining.min(POLL))
                .send()
                .is_ok_and(|r| r.status().is_success());
        }
        thread::sleep(
            Duration::from_millis(50).min(deadline.saturating_duration_since(Instant::now())),
        );
    }
    eprintln!("[ai_service] 优雅退出超时，终止进程组");
    if let Err(error) = child.kill() {
        eprintln!("[ai_service] 终止进程组失败: {error}");
    }
}

// 启动、探活和退出在同一线程串行处理，旧实例不会覆盖新实例的状态。
fn monitor(
    app: &AppHandle,
    client: &Client,
    stop: &mpsc::Receiver<Instant>,
    child: &mut dyn ChildWrapper,
    port: u16,
) -> Result<(), String> {
    let health = format!("http://127.0.0.1:{port}/health");
    let started = Instant::now();
    let deadline = started + START_TIMEOUT;
    let mut ready = false;
    loop {
        if let Some(status) = child
            .try_wait()
            .map_err(|e| format!("无法检查 sidecar: {e}"))?
        {
            return Err(format!("sidecar 已退出: {status}"));
        }
        if !ready {
            if Instant::now() >= deadline {
                return Err("sidecar 健康检查超时".into());
            }
            if client
                .get(&health)
                .send()
                .is_ok_and(|r| r.status().is_success())
            {
                ready = true;
                #[cfg(debug_assertions)]
                eprintln!(
                    "[ai_service] 健康检查通过，耗时 {} ms",
                    started.elapsed().as_millis()
                );
                set_status(app, "ready", Some(port), None);
            }
        }
        match stop.recv_timeout(POLL) {
            Ok(deadline) => {
                shutdown(client, child, port, deadline);
                return Ok(());
            }
            Err(mpsc::RecvTimeoutError::Disconnected) => return Ok(()),
            Err(mpsc::RecvTimeoutError::Timeout) => {}
        }
    }
}

const RESTART_DELAYS: [u64; 3] = [1, 2, 4];
const STABLE_TIME: Duration = Duration::from_secs(60);

#[derive(Default)]
struct RestartPolicy {
    attempts: usize,
}

impl RestartPolicy {
    fn next_delay(&mut self, uptime: Duration) -> Option<Duration> {
        if uptime >= STABLE_TIME {
            self.attempts = 0;
        }
        let seconds = *RESTART_DELAYS.get(self.attempts)?;
        self.attempts += 1;
        Some(Duration::from_secs(seconds))
    }
}

fn supervise(app: &AppHandle, stop: mpsc::Receiver<Instant>) -> Result<(), String> {
    let client = Client::builder()
        .no_proxy()
        .redirect(reqwest::redirect::Policy::none())
        .timeout(Duration::from_millis(400))
        .build()
        .map_err(|e| format!("HTTP 客户端不可用: {e}"))?;
    let mut policy = RestartPolicy::default();
    while matches!(stop.try_recv(), Err(mpsc::TryRecvError::Empty)) {
        set_status(app, "starting", None, None);
        let (mut child, port) = spawn(app)?;
        set_status(app, "starting", Some(port), None);
        let started = Instant::now();
        let failure = match monitor(app, &client, &stop, child.as_mut(), port) {
            Ok(()) => return Ok(()),
            Err(error) => error,
        };
        // 等旧进程树释放后再进入退避期，退出请求可以立即中断等待。
        drop(child);
        let Some(delay) = policy.next_delay(started.elapsed()) else {
            return Err(format!("{failure}，已达到连续重启上限"));
        };
        let message = format!(
            "{failure}，{} 秒后重启（第 {} 次）",
            delay.as_secs(),
            policy.attempts
        );
        eprintln!("[ai_service] {message}");
        set_status(app, "restarting", None, Some(message));
        if !matches!(
            stop.recv_timeout(delay),
            Err(mpsc::RecvTimeoutError::Timeout)
        ) {
            break;
        }
    }
    Ok(())
}

pub fn start(app: AppHandle) {
    let service = app.state::<ServiceState>();
    let mut worker = service.worker.lock().unwrap();
    if worker.is_some() {
        return;
    }
    let (stop, rx) = mpsc::channel();
    let handle = app.clone();
    let thread = thread::spawn(move || {
        if let Err(error) = supervise(&handle, rx) {
            eprintln!("[ai_service] {error}");
            set_status(&handle, "failed", None, Some(error));
        }
    });
    *worker = Some(Worker { stop, thread });
}

pub fn stop(app: &AppHandle) {
    let service = app.state::<ServiceState>();
    let worker = service.worker.lock().unwrap().take();
    if let Some(worker) = worker {
        let _ = worker.stop.send(Instant::now() + STOP_TIMEOUT);
        if worker.thread.join().is_err() {
            eprintln!("[ai_service] 监控线程异常退出");
        }
        set_status(app, "stopped", None, None);
    }
}

pub fn snapshot(app: &AppHandle) -> ServiceStatusSnapshot {
    app.state::<ServiceState>()
        .status
        .lock()
        .map(|status| status.clone())
        .unwrap_or_default()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rapid_failures_exhaust_the_restart_budget() {
        let mut policy = RestartPolicy::default();
        let mut next = || {
            policy
                .next_delay(Duration::from_secs(1))
                .map(|d| d.as_secs())
        };
        assert_eq!(
            [next(), next(), next(), next()],
            [Some(1), Some(2), Some(4), None]
        );
    }

    #[test]
    fn stable_run_resets_the_restart_budget() {
        let mut policy = RestartPolicy::default();
        policy.next_delay(Duration::ZERO);
        assert_eq!(
            policy.next_delay(STABLE_TIME - Duration::from_secs(1)),
            Some(Duration::from_secs(2))
        );
        assert_eq!(policy.next_delay(STABLE_TIME), Some(Duration::from_secs(1)));
    }
}
