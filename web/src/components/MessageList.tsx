import { memo, useEffect, useState } from 'react';
import { rest } from '../api/rest';
import type { ChatImage, ChatMessage } from '../stores/chat';

function formatTime(ts: number): string {
  const d = new Date(ts);
  const hh = String(d.getHours()).padStart(2, '0');
  const mm = String(d.getMinutes()).padStart(2, '0');
  return `${hh}:${mm}`;
}

/// 历史消息只存上传 id（需 Bearer 拉取）；乐观消息带本地 object URL。
function ChatImageThumb({ image }: { image: ChatImage }) {
  const [url, setUrl] = useState(image.url ?? '');
  const [failed, setFailed] = useState(false);

  useEffect(() => {
    if (image.url) {
      setUrl(image.url);
      return;
    }
    let cancelled = false;
    let objectUrl = '';
    rest
      .fetchUploadBlob(image.id)
      .then((u) => {
        if (cancelled) {
          URL.revokeObjectURL(u);
        } else {
          objectUrl = u;
          setUrl(u);
        }
      })
      .catch(() => setFailed(true));
    return () => {
      cancelled = true;
      if (objectUrl) URL.revokeObjectURL(objectUrl);
    };
  }, [image.id, image.url]);

  if (failed) return <span className="chat-attachment-missing">[图片]</span>;
  if (!url) return <span className="chat-attachment-loading">…</span>;
  return (
    <img
      className="chat-attachment-thumb"
      src={url}
      alt="附件"
      onClick={() => window.open(url, '_blank')}
    />
  );
}

function MessageImages({ images }: { images?: ChatImage[] }) {
  if (!images || images.length === 0) return null;
  return (
    <div className="bubble-images">
      {images.map((image) => (
        <ChatImageThumb key={image.id} image={image} />
      ))}
    </div>
  );
}

function MessageBubble({ msg }: { msg: ChatMessage }) {
  if (msg.role === 'user') {
    return (
      <div className="msg msg-user">
        <div className="bubble bubble-user">
          <MessageImages images={msg.images} />
          {msg.content}
          <span className="tail tail-user" />
        </div>
        <span className="msg-time">{formatTime(msg.ts)}</span>
      </div>
    );
  }
  return (
    <div className="msg msg-assistant">
      <span className="msg-time">{formatTime(msg.ts)}</span>
      <div className={`bubble bubble-assistant ${msg.streaming ? 'streaming' : ''}`}>
        {msg.content || (msg.streaming ? '' : '…')}
        {msg.streaming && <span className="cursor">▍</span>}
        <span className="tail tail-assistant" />
      </div>
    </div>
  );
}

export default memo(function MessageList({ messages }: { messages: ChatMessage[] }) {
  if (messages.length === 0) {
    return (
      <div className="chat-empty">
        与 AI 智能体开始对话吧
        <br />
        <small>支持工具调用、记忆与多角色</small>
      </div>
    );
  }
  return (
    <>
      {messages.map((m) => (
        <MessageBubble key={m.id} msg={m} />
      ))}
    </>
  );
});
