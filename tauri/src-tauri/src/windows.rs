use tauri::{AppHandle, Emitter, Manager, PhysicalPosition, WebviewWindow, WindowEvent};

#[tauri::command]
pub async fn cursor(pet: WebviewWindow, outside: bool) -> tauri::Result<(f64, f64)> {
    let origin = pet.inner_position()?;
    let scale = pet.scale_factor()?;
    // 窗口外只轮询全局指针，避免为每次采样跨进程传递坐标。
    for _ in 0..20 {
        let point = pet.cursor_position()?;
        let x = (point.x - origin.x as f64) / scale;
        let y = (point.y - origin.y as f64) / scale;
        if !outside || ((0.0..320.0).contains(&x) && (0.0..320.0).contains(&y)) {
            return Ok((x, y));
        }
        tokio::time::sleep(std::time::Duration::from_millis(40)).await;
    }
    Ok((-1., -1.))
}

#[tauri::command]
pub fn passthrough(pet: WebviewWindow, ignore: bool) -> tauri::Result<()> {
    pet.set_ignore_cursor_events(ignore)
}

fn place(app: &AppHandle) -> tauri::Result<()> {
    let (Some(pet), Some(chat)) = (
        app.get_webview_window("pet"),
        app.get_webview_window("overlays"),
    ) else {
        return Ok(());
    };
    let mut pos = pet.outer_position()?;
    let size = chat.outer_size()?;
    pos.y -= size.height as i32;
    if let Some(m) = pet.current_monitor()? {
        let area = m.work_area();
        if pos.y < area.position.y {
            pos.y += size.height as i32 + pet.outer_size()?.height as i32;
        }
        pos.x = pos.x.clamp(
            area.position.x,
            area.position.x + area.size.width.saturating_sub(size.width) as i32,
        );
        pos.y = pos.y.clamp(
            area.position.y,
            area.position.y + area.size.height.saturating_sub(size.height) as i32,
        );
    }
    chat.set_position(PhysicalPosition::new(pos.x, pos.y))
}

fn auxiliary(app: &AppHandle, label: &str) -> tauri::Result<WebviewWindow> {
    if let Some(window) = app.get_webview_window(label) {
        return Ok(window);
    }
    let config = app
        .config()
        .app
        .windows
        .iter()
        .find(|w| w.label == label)
        .ok_or(tauri::Error::WindowNotFound)?;
    tauri::WebviewWindowBuilder::from_config(app, config)?.build()
}

#[tauri::command]
pub async fn show_chat(app: AppHandle, visible: bool) -> tauri::Result<()> {
    if !visible {
        if let Some(chat) = app.get_webview_window("overlays") {
            chat.hide()?;
        }
        return Ok(());
    }
    let chat = auxiliary(&app, "overlays")?;
    place(&app)?;
    chat.show()?;
    chat.set_focus()?;
    chat.emit_to("overlays", "focus-input", ())
}

#[tauri::command]
pub async fn pet_menu(pet: WebviewWindow) -> tauri::Result<()> {
    use tauri::menu::MenuBuilder;
    let menu = MenuBuilder::new(&pet)
        .text("input", "打开对话")
        .text("hide", "收起对话")
        .text("settings", "角色设置（原型）")
        .build()?;
    pet.popup_menu(&menu)
}

pub fn menu_event(app: &AppHandle, event: tauri::menu::MenuEvent) {
    let handle = app.clone();
    tauri::async_runtime::spawn(async move {
        let result = match event.id().as_ref() {
            "input" => show_chat(handle, true).await,
            "hide" => show_chat(handle, false).await,
            "settings" => auxiliary(&handle, "settings").and_then(|w| {
                w.show()?;
                w.set_focus()
            }),
            _ => return,
        };
        if let Err(err) = result {
            eprintln!("无法操作辅助窗口: {err}");
        }
    });
}

pub fn on_event(window: &tauri::Window, event: &WindowEvent) {
    match (window.label(), event) {
        ("pet", WindowEvent::Moved(_)) => {
            if window
                .get_webview_window("overlays")
                .is_some_and(|w| w.is_visible().unwrap_or(false))
            {
                let _ = place(window.app_handle());
            }
        }
        ("pet", WindowEvent::Destroyed) => window.app_handle().exit(0),
        (_, WindowEvent::CloseRequested { api, .. }) if window.label() != "pet" => {
            api.prevent_close();
            let _ = window.hide();
        }
        _ => (),
    }
}
