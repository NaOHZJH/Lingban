use futures_util::{SinkExt, StreamExt};
use serde_json::{Value, json};
use std::sync::{
    Mutex,
    atomic::{AtomicU64, Ordering},
};
use tauri::{AppHandle, Emitter, State};
use tokio::sync::watch;
use tokio_tungstenite::{connect_async, tungstenite::Message};

#[derive(Default)]
pub struct Chat(Mutex<Option<watch::Sender<()>>>);

#[tauri::command]
pub fn cancel_chat(chat: State<'_, Chat>) {
    if let Some(tx) = chat.0.lock().unwrap().as_ref() {
        let _ = tx.send(());
    }
}

fn emotion(event: &Value) -> Option<&str> {
    if event["type"] != "emotion" {
        return None;
    }
    Some(match event["payload"]["value"].as_str() {
        Some(value @ ("happy" | "sad" | "curious")) => value,
        _ => "neutral",
    })
}

#[tauri::command]
pub async fn send_chat(app: AppHandle, chat: State<'_, Chat>, text: String) -> Result<(), String> {
    let status = crate::service::snapshot(&app);
    let port = status
        .port
        .filter(|_| status.state == "ready")
        .ok_or("服务尚未就绪")?;
    let (tx, rx) = watch::channel(());
    {
        let mut active = chat.0.lock().unwrap();
        if active.is_some() {
            return Err("请等待上次请求结束".into());
        }
        *active = Some(tx);
    }
    let result = exchange(port, &text, rx, |event| {
        if let Some(value) = emotion(&event) {
            let _ = app.emit_to("pet", "pet-emotion", value);
        }
        let _ = app.emit_to("overlays", "chat-event", event);
    })
    .await;
    *chat.0.lock().unwrap() = None;
    result.map_err(String::from)
}

// Phase 0 每轮独立连接，同一进程沿用会话，断开后不重放。
async fn exchange(
    port: u16,
    text: &str,
    mut cancel: watch::Receiver<()>,
    mut emit: impl FnMut(Value),
) -> Result<(), &'static str> {
    static NEXT: AtomicU64 = AtomicU64::new(1);
    let id = format!("req_{}", NEXT.fetch_add(1, Ordering::Relaxed));
    let session = format!("pet_{}", std::process::id());
    let message = |kind: &str, payload: Value| {
        let envelope = json!({
            "protocol_version": "0.1",
            "session_id": session,
            "request_id": id,
            "type": kind,
            "payload": payload,
        });
        Message::text(envelope.to_string())
    };
    let (mut ws, _) = connect_async(format!("ws://127.0.0.1:{port}/ws"))
        .await
        .map_err(|_| "无法连接服务")?;
    const OFFLINE: &str = "服务连接已断开";
    ws.send(message("user_message", json!({"text":text})))
        .await
        .map_err(|_| OFFLINE)?;
    let mut cancelled = false;
    loop {
        tokio::select! {
            biased;
            _ = cancel.changed(), if !cancelled => {
                cancelled = true;
                ws.send(message("cancel", json!({}))).await.map_err(|_| OFFLINE)?;
            }
            frame = ws.next() => {
                let data = match frame {
                    Some(Ok(Message::Text(data))) => data,
                    Some(Ok(Message::Ping(_) | Message::Pong(_))) => continue,
                    _ => return Err(OFFLINE),
                };
                let event: Value = serde_json::from_str(&data).map_err(|_| "服务响应格式错误")?;
                if event["session_id"] != session || event["request_id"] != id { continue; }
                let terminal = event["type"] == "done" || event["type"] == "error";
                if !cancelled || terminal { emit(event); }
                if terminal {
                    let _ = ws.close(None).await;
                    return Ok(());
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pet_only_receives_protocol_emotions() {
        let event = |value: &str| json!({"type":"emotion","payload":{"value":value}});
        for value in ["neutral", "happy", "sad", "curious"] {
            assert_eq!(emotion(&event(value)), Some(value));
        }
        assert_eq!(emotion(&event("unknown")), Some("neutral"));
        assert_eq!(emotion(&json!({"type":"text_delta"})), None);
    }

    #[tokio::test]
    #[ignore = "需要 LINGBAN_MOCK_PORT 指定本机 mock 服务"]
    async fn mock_stream_and_cancel() {
        let port = std::env::var("LINGBAN_MOCK_PORT").unwrap().parse().unwrap();
        for stop in [false, true] {
            let (tx, rx) = watch::channel(());
            let mut signal = Some(tx);
            let mut seq = 0;
            let mut status = Value::Null;
            exchange(port, "你好，测试流式消息与取消", rx, |e| {
                assert_eq!(e["protocol_version"], "0.1");
                match e["type"].as_str().unwrap() {
                    "text_delta" => {
                        assert_eq!(e["payload"]["seq"], seq);
                        seq += 1;
                        if stop {
                            signal.take().unwrap().send(()).unwrap();
                        }
                    }
                    "done" => status = e["payload"]["status"].clone(),
                    "emotion" => (),
                    _ => panic!("unexpected event"),
                }
            })
            .await
            .unwrap();
            assert!(if stop { seq == 1 } else { seq > 1 });
            assert_eq!(status, if stop { "cancelled" } else { "completed" });
        }
    }

    #[tokio::test]
    async fn disconnect_ends_wait() {
        let server = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
        let port = server.local_addr().unwrap().port();
        let (_tx, rx) = watch::channel(());
        let peer = async {
            let mut ws = tokio_tungstenite::accept_async(server.accept().await.unwrap().0)
                .await
                .unwrap();
            ws.next().await.unwrap().unwrap();
            ws.close(None).await.unwrap();
        };
        let (_, result) = tokio::join!(peer, exchange(port, "你好", rx, |_| panic!()));
        assert_eq!(result, Err("服务连接已断开"));
    }
}
