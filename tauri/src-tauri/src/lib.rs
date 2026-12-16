mod chat;
mod service;
mod windows;

use tauri::Manager;

// Learn more about Tauri commands at https://tauri.app/develop/calling-rust/
#[tauri::command]
fn greet(name: &str) -> String {
    format!("Hello, {}! You've been greeted from Rust!", name)
}

#[tauri::command]
fn service_status(app: tauri::AppHandle) -> service::ServiceStatusSnapshot {
    service::snapshot(&app)
}

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    let app = tauri::Builder::default()
        // 在 setup 启动 sidecar 前拦截重复实例。
        .plugin(tauri_plugin_single_instance::init(|app, _, _| {
            if let Some(pet) = app.get_webview_window("pet") {
                let _ = pet.show();
                let _ = pet.unminimize();
                let _ = pet.set_focus();
            }
        }))
        .plugin(tauri_plugin_opener::init())
        .plugin(tauri_plugin_shell::init())
        .on_menu_event(windows::menu_event)
        .on_window_event(windows::on_event)
        .manage(chat::Chat::default())
        .manage(service::ServiceState::default())
        .invoke_handler(tauri::generate_handler![
            greet,
            service_status,
            chat::send_chat,
            chat::cancel_chat,
            windows::pet_menu,
            windows::cursor,
            windows::set_pet_scale,
            windows::passthrough,
            windows::show_chat
        ])
        .setup(|app| {
            service::start(app.handle().clone());
            Ok(())
        })
        .build(tauri::generate_context!())
        .expect("error while building tauri application");

    app.run(|app_handle, event| {
        if let tauri::RunEvent::Exit = event {
            service::stop(app_handle);
        }
    });
}
