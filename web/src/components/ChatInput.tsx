import { useRef, useState } from 'react';
import { rest, type UploadedImage } from '../api/rest';

interface Props {
  disabled?: boolean;
  streaming?: boolean;
  onSend: (text: string, images: UploadedImage[]) => void;
  onStop: () => void;
}

interface PendingImage {
  file: File;
  previewUrl: string;
}

const MAX_IMAGES = 4;

export default function ChatInput({ disabled, streaming, onSend, onStop }: Props) {
  const [text, setText] = useState('');
  const [pending, setPending] = useState<PendingImage[]>([]);
  const [uploading, setUploading] = useState(false);
  const [error, setError] = useState('');
  const fileRef = useRef<HTMLInputElement>(null);

  const addFiles = (files: FileList | File[]) => {
    const images = Array.from(files).filter((f) => f.type.startsWith('image/'));
    if (images.length === 0) return;
    setPending((previous) => {
      const next = [...previous];
      for (const file of images) {
        if (next.length >= MAX_IMAGES) break;
        next.push({ file, previewUrl: URL.createObjectURL(file) });
      }
      return next;
    });
  };

  const removeAt = (index: number) => {
    setPending((previous) => {
      const removed = previous[index];
      if (removed) URL.revokeObjectURL(removed.previewUrl);
      return previous.filter((_, i) => i !== index);
    });
  };

  const submit = async () => {
    if (streaming || uploading || disabled) return;
    const trimmed = text.trim();
    if (!trimmed && pending.length === 0) return;

    setError('');
    setUploading(true);
    try {
      const images: UploadedImage[] = [];
      for (const item of pending) {
        const uploaded = await rest.uploadImage(item.file);
        images.push({ id: uploaded.id, url: item.previewUrl });
      }
      onSend(trimmed, images);
      setText('');
      // 预览 URL 交给消息气泡继续显示，不 revoke
      setPending([]);
    } catch (e) {
      setError(e instanceof Error ? e.message : '图片上传失败');
    } finally {
      setUploading(false);
    }
  };

  const canSend =
    !disabled && !streaming && !uploading && (text.trim().length > 0 || pending.length > 0);

  return (
    <div
      className="chat-input-wrap"
      onDragOver={(e) => {
        if (e.dataTransfer.types.includes('Files')) e.preventDefault();
      }}
      onDrop={(e) => {
        if (e.dataTransfer.files.length > 0) {
          e.preventDefault();
          addFiles(e.dataTransfer.files);
        }
      }}
    >
      {pending.length > 0 && (
        <div className="chat-attachments">
          {pending.map((item, index) => (
            <div className="chat-attachment" key={item.previewUrl}>
              <img src={item.previewUrl} alt="待发送图片" />
              <button
                type="button"
                className="chat-attachment-remove"
                onClick={() => removeAt(index)}
                title="移除"
              >
                ×
              </button>
            </div>
          ))}
        </div>
      )}

      <div className="chat-input">
      <textarea
        value={text}
        placeholder={
          streaming
            ? 'AI 正在回复…'
            : `输入消息,Enter 发送,Shift+Enter 换行（可粘贴/拖入图片，最多 ${MAX_IMAGES} 张）`
        }
        disabled={disabled || streaming}
        onChange={(e) => setText(e.target.value)}
        onPaste={(e) => {
          const files = Array.from(e.clipboardData.files).filter((f) =>
            f.type.startsWith('image/'),
          );
          if (files.length > 0) {
            e.preventDefault();
            addFiles(files);
          }
        }}
        onKeyDown={(e) => {
          if (e.key === 'Enter' && !e.shiftKey) {
            e.preventDefault();
            void submit();
          }
        }}
        rows={2}
      />

      <div className="chat-input-actions">
        <input
          ref={fileRef}
          type="file"
          accept="image/png,image/jpeg,image/webp,image/gif"
          multiple
          hidden
          onChange={(e) => {
            if (e.target.files) addFiles(e.target.files);
            e.target.value = '';
          }}
        />
        <button
          type="button"
          className="btn"
          onClick={() => fileRef.current?.click()}
          disabled={disabled || streaming || pending.length >= MAX_IMAGES}
          title="添加图片"
        >
          📎 图片
        </button>
        {streaming ? (
          <button className="btn btn-danger" onClick={onStop}>
            停止
          </button>
        ) : (
          <button className="btn btn-primary" onClick={() => void submit()} disabled={!canSend}>
            {uploading ? '上传中…' : '发送'}
          </button>
        )}
      </div>
      </div>
      {error && <div className="chat-input-error">{error}</div>}
    </div>
  );
}
