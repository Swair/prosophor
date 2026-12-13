import { useEffect, useState } from 'react';
import { useNavigate } from 'react-router-dom';
import { rest } from '../api/rest';
import { useAuthStore } from '../stores/auth';

/// 角色 emoji 映射(展示用;无匹配用 🤖)
const ROLE_EMOJI: Record<string, string> = {
  default: '🤖',
  ayaka: '❄️',
  kazuha: '🍁',
  keqing: '⚡',
  sayu: '🍃',
  'skirk-2': '🗡️',
  'linnea-2': '🌹',
  architect: '🏗️',
  coder: '💻',
  reviewer: '🔍',
  teacher: '📚',
  disk_cleaner: '🧹',
  skills_creator: '🛠️',
};

type Theme = 'modern' | 'classic';

/// 切换 body 上的主题标记并持久化(对应 index.css 的 html[data-theme] 规则)。
function applyTheme(theme: Theme) {
  if (theme === 'classic') {
    document.documentElement.dataset.theme = 'classic';
  } else {
    delete document.documentElement.dataset.theme;
  }
  try {
    localStorage.setItem('prosophor-theme', theme);
  } catch {
    // 隐私模式下忽略
  }
}

/// 左侧角色侧边栏:常驻,点击切换 /chat/:roleId;底部用户信息 + 主题/退出。
export default function RoleSidebar({ currentRoleId }: { currentRoleId: string }) {
  const navigate = useNavigate();
  const user = useAuthStore((s) => s.user);
  const logout = useAuthStore((s) => s.logout);
  const [roles, setRoles] = useState<string[]>([]);
  const [theme, setTheme] = useState<Theme>(() =>
    document.documentElement.dataset.theme === 'classic' ? 'classic' : 'modern',
  );

  useEffect(() => {
    rest.roles().then((r) => setRoles(r.roles)).catch(() => {});
  }, []);

  return (
    <aside className="sidebar">
      <div className="sidebar-title">Prosophor</div>
      <div className="sidebar-list">
        {roles.map((role) => (
          <div
            key={role}
            className={`sidebar-item ${role === currentRoleId ? 'active' : ''}`}
            onClick={() => navigate(`/chat/${role}`)}
          >
            <span className="sidebar-emoji">{ROLE_EMOJI[role] ?? '🤖'}</span>
            <span className="sidebar-name">{role}</span>
          </div>
        ))}
      </div>
      <div className="sidebar-user">
        <span>{user?.display_name ?? user?.username}</span>
        <button
          className="btn-link btn-theme"
          aria-label="切换主题"
          title={theme === 'modern' ? '切换到经典主题' : '切换到现代主题'}
          onClick={() => {
            const next: Theme = theme === 'modern' ? 'classic' : 'modern';
            setTheme(next);
            applyTheme(next);
          }}
        >
          ◐
        </button>
        <button
          className="btn-link"
          onClick={() => {
            logout();
            window.location.reload();
          }}
        >
          退出
        </button>
      </div>
    </aside>
  );
}
