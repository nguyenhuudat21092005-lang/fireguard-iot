import { useState, useEffect } from 'react'
import { onAuthStateChanged, signInWithEmailAndPassword, signOut } from 'firebase/auth'
import { auth, database } from './firebase'
import { onValue, ref, update, query, limitToLast } from 'firebase/database'
import './App.css'

const ALARM_INFO = {
  SAFE: { label: 'An toàn', cls: 'safe-text', icon: 'success', text: 'Hệ thống trở lại an toàn' },
  SMOKE: { label: 'Có khói / gas', cls: 'danger-text', icon: 'warn', text: 'Phát hiện khói / gas' },
  FIRE: { label: 'Có lửa', cls: 'danger-text', icon: 'danger', text: 'Phát hiện lửa' },
  FIRE_SMOKE: { label: 'Lửa + khói', cls: 'danger-text', icon: 'danger', text: 'Phát hiện lửa và khói' }
}

const formatTime = (ms) => (ms ? new Date(ms).toLocaleString('vi-VN') : '--')

function StatCard({ icon, tone, label, note, children }) {
  return (
    <div className="stat-card">
      <div className={`stat-icon ${tone}`}>{icon}</div>
      <div className="stat-label">{label}</div>
      <div className="stat-value">{children}</div>
      <div className="stat-note">{note}</div>
    </div>
  )
}

function DeviceCard({ icon, title, desc, on, onLabel = 'ĐANG BẬT', offLabel = 'ĐANG TẮT', btnText, disabled, onClick }) {
  return (
    <div className="device-card">
      <div className="device-top">
        <span className="device-icon">{icon}</span>
        <span className={on ? 'badge on' : 'badge off'}>{on ? onLabel : offLabel}</span>
      </div>
      <h3>{title}</h3>
      <p>{desc}</p>
      <button className="toggle-button" disabled={disabled} onClick={onClick}>{btnText}</button>
    </div>
  )
}

function GasChart({ data }) {
  const W = 600, H = 230, padL = 38, padR = 14, padT = 16, padB = 22
  const maxY = 4095
  const innerW = W - padL - padR
  const innerH = H - padT - padB
  const pts = data.map((v, i) => ({
    x: padL + (data.length > 1 ? (i / (data.length - 1)) * innerW : 0),
    y: padT + innerH - (Math.min(Math.max(v, 0), maxY) / maxY) * innerH
  }))

  // Đường cong mượt kiểu sóng: nối các điểm bằng cubic Bézier
  let line = `M ${pts[0].x} ${pts[0].y}`
  for (let i = 1; i < pts.length; i++) {
    const mx = (pts[i - 1].x + pts[i].x) / 2
    line += ` C ${mx} ${pts[i - 1].y}, ${mx} ${pts[i].y}, ${pts[i].x} ${pts[i].y}`
  }
  const baseY = padT + innerH
  const area = `${line} L ${pts[pts.length - 1].x} ${baseY} L ${pts[0].x} ${baseY} Z`
  const last = pts[pts.length - 1]
  const ticks = [0, 1024, 2048, 3072, 4095]

  return (
    <svg viewBox={`0 0 ${W} ${H}`} style={{ width: '100%', height: 'auto', display: 'block' }} role="img" aria-label="Biểu đồ khí gas MQ-2">
      <defs>
        <linearGradient id="gasFill" x1="0" y1="0" x2="0" y2="1">
          <stop offset="0%" stopColor="#e9a23b" stopOpacity="0.35" />
          <stop offset="100%" stopColor="#e9a23b" stopOpacity="0.02" />
        </linearGradient>
      </defs>
      {ticks.map((t) => {
        const y = padT + innerH - (t / maxY) * innerH
        return (
          <g key={t}>
            <line x1={padL} x2={W - padR} y1={y} y2={y} stroke="#edf0f5" />
            <text x={padL - 6} y={y + 3} textAnchor="end" fontSize="10" fill="#8994a5">{t}</text>
          </g>
        )
      })}
      <path d={area} fill="url(#gasFill)" />
      <path d={line} fill="none" stroke="#e9a23b" strokeWidth="2.5" strokeLinecap="round" strokeLinejoin="round" />
      <circle cx={last.x} cy={last.y} r="4.5" fill="#e9a23b" stroke="#fff" strokeWidth="2" />
      <text x={Math.min(last.x, W - padR - 18)} y={Math.max(last.y - 10, 12)} textAnchor="middle" fontSize="11" fontWeight="bold" fill="#65748a">
        {data[data.length - 1]}
      </text>
    </svg>
  )
}

function App() {
  const [user, setUser] = useState(null)
  const [authLoading, setAuthLoading] = useState(true)
  const [email, setEmail] = useState('')
  const [password, setPassword] = useState('')
  const [loginError, setLoginError] = useState('')
  const [loginLoading, setLoginLoading] = useState(false)
  const [databaseStatus, setDatabaseStatus] = useState('Đang kiểm tra...')

  // Theo dõi trạng thái đăng nhập Firebase
  useEffect(() => {
    const unsubscribe = onAuthStateChanged(auth, (currentUser) => {
      setUser(currentUser)
      setAuthLoading(false)
    })

    return () => unsubscribe()
  }, [])

  const handleLogin = async (event) => {
    event.preventDefault()
    setLoginError('')
    setLoginLoading(true)

    try {
      await signInWithEmailAndPassword(auth, email.trim(), password)
    } catch (error) {
      console.error('Lỗi đăng nhập:', error)
      setLoginError(
        error.code === 'auth/invalid-credential' ||
          error.code === 'auth/wrong-password' ||
          error.code === 'auth/user-not-found'
          ? 'Email hoặc mật khẩu không chính xác.'
          : error.code === 'auth/too-many-requests'
            ? 'Bạn đã thử đăng nhập quá nhiều lần. Hãy thử lại sau.'
            : 'Không thể đăng nhập. Vui lòng kiểm tra kết nối và thử lại.'
      )
    } finally {
      setLoginLoading(false)
    }
  }

  const handleLogout = async () => {
    try {
      await signOut(auth)
    } catch (error) {
      console.error('Lỗi đăng xuất:', error)
      alert('Không thể đăng xuất. Vui lòng thử lại.')
    }
  }


  // Kiểm tra kết nối Firebase bằng nhánh sensors
  // Không đọc đường dẫn gốc "/" vì Firebase Rules không cấp quyền tại đây.
  useEffect(() => {
    if (!user) {
      setDatabaseStatus('Chưa đăng nhập')
      return
    }

    const databaseRef = ref(database, 'sensors')

    const unsubscribe = onValue(
      databaseRef,
      () => {
        setDatabaseStatus('Đã kết nối Firebase')
      },
      (error) => {
        console.error('Lỗi kết nối Realtime Database:', error)
        setDatabaseStatus('Không có quyền truy cập')
      }
    )

    return () => unsubscribe()
  }, [user])


  // Dữ liệu thật do ESP32 ghi vào nhánh sensors/
  const [sensor, setSensor] = useState({
    gasAnalog: 0, smoke: false, flame: false, alarmState: 'SAFE',
    pump: false, fan: false, door: false, mode: 'AUTO', peopleInside: 0, updatedAt: 0
  })
  const [gasHistory, setGasHistory] = useState(Array(30).fill(0))
  const [sensorDataReady, setSensorDataReady] = useState(false)
  const [alerts, setAlerts] = useState([])
  const [rfidLogs, setRfidLogs] = useState([])
  const [now, setNow] = useState(Date.now())
  const [commandError, setCommandError] = useState('')

  useEffect(() => {
    const timer = setInterval(() => setNow(Date.now()), 1000)
    return () => clearInterval(timer)
  }, [])

  useEffect(() => {
    if (!user) return

    const unsubSensors = onValue(
      ref(database, 'sensors'),
      (snapshot) => {
        const data = snapshot.val()
        if (!data || !Number.isFinite(Number(data.gasAnalog))) {
          setSensorDataReady(false)
          return
        }
        const gas = Number(data.gasAnalog)
        setSensor({
          gasAnalog: gas,
          smoke: !!data.smoke,
          flame: !!data.flame,
          alarmState: ALARM_INFO[data.alarmState] ? data.alarmState : 'SAFE',
          pump: !!data.pump,
          fan: !!data.fan,
          door: !!data.door,
          mode: data.mode === 'MANUAL' ? 'MANUAL' : 'AUTO',
          peopleInside: Number(data.peopleInside ?? 0),
          updatedAt: Number(data.updatedAt ?? 0)
        })
        setSensorDataReady(true)
        setGasHistory((prev) => [...prev.slice(1), gas])
      },
      (error) => {
        console.error('Không đọc được sensors:', error)
        setSensorDataReady(false)
      }
    )

    const readList = (path, setter) =>
      onValue(
        query(ref(database, path), limitToLast(8)),
        (snapshot) => {
          const rows = []
          snapshot.forEach((child) => { rows.push({ id: child.key, ...child.val() }) })
          setter(rows.reverse())
        },
        (error) => console.error(`Không đọc được ${path}:`, error)
      )

    const unsubAlerts = readList('alerts', setAlerts)
    const unsubRfid = readList('rfidLogs', setRfidLogs)

    return () => { unsubSensors(); unsubAlerts(); unsubRfid() }
  }, [user])

  // ESP32 được coi là trực tuyến nếu cập nhật trong 15 giây gần nhất
  const deviceOnline = sensorDataReady && sensor.updatedAt > 0 && now - sensor.updatedAt < 15000
  const alarmInfo = ALARM_INFO[sensor.alarmState]
  const inAlarm = sensor.alarmState !== 'SAFE'
  const manual = sensor.mode === 'MANUAL'

  // Gửi TOÀN BỘ trạng thái mong muốn + seq mới; ESP32 chỉ thực thi khi seq đổi.
  const sendControl = async (changes) => {
    setCommandError('')
    try {
      await update(ref(database, 'control'), {
        mode: sensor.mode,
        pump: sensor.pump,
        fan: sensor.fan,
        door: sensor.door,
        ...changes,
        seq: Date.now()
      })
    } catch (error) {
      console.error('Lỗi gửi lệnh:', error)
      setCommandError('Không gửi được lệnh. Kiểm tra kết nối và quyền ghi Firebase.')
    }
  }

  const changeMode = (nextMode) =>
    sendControl(nextMode === 'AUTO' ? { mode: 'AUTO', pump: false, fan: false } : { mode: 'MANUAL' })

  if (authLoading) {
    return (
      <div style={loginPageStyle}>
        <div style={loginCardStyle}>
          <div style={{ fontSize: '42px', marginBottom: '12px' }}>🔥</div>
          <h2 style={{ margin: '0 0 8px', color: '#172033' }}>FireGuard</h2>
          <p style={{ margin: 0, color: '#64748b' }}>Đang kiểm tra đăng nhập...</p>
        </div>
      </div>
    )
  }

  if (!user) {
    return (
      <div style={loginPageStyle}>
        <form onSubmit={handleLogin} style={loginCardStyle}>
          <div style={{ fontSize: '42px', marginBottom: '8px' }}>🔥</div>
          <div style={{ color: '#e65b32', fontSize: '12px', fontWeight: 700, letterSpacing: '2px' }}>
            IOT MONITORING SYSTEM
          </div>
          <h1 style={{ margin: '8px 0', color: '#172033', fontSize: '28px' }}>FireGuard</h1>
          <p style={{ margin: '0 0 28px', color: '#64748b', fontSize: '14px' }}>
            Đăng nhập để quản lý hệ thống báo cháy
          </p>

          <label style={loginLabelStyle} htmlFor="login-email">Email</label>
          <input
            id="login-email"
            type="email"
            autoComplete="username"
            required
            value={email}
            onChange={(event) => setEmail(event.target.value)}
            placeholder="Nhập email quản trị"
            style={loginInputStyle}
          />

          <label style={loginLabelStyle} htmlFor="login-password">Mật khẩu</label>
          <input
            id="login-password"
            type="password"
            autoComplete="current-password"
            required
            value={password}
            onChange={(event) => setPassword(event.target.value)}
            placeholder="Nhập mật khẩu"
            style={loginInputStyle}
          />

          {loginError && (
            <div role="alert" style={loginErrorStyle}>
              {loginError}
            </div>
          )}

          <button type="submit" disabled={loginLoading} style={loginButtonStyle}>
            {loginLoading ? 'ĐANG ĐĂNG NHẬP...' : 'ĐĂNG NHẬP'}
          </button>

          <p style={{ margin: '20px 0 0', color: '#94a3b8', fontSize: '12px' }}>
            Chỉ tài khoản quản trị được cấp quyền mới có thể truy cập.
          </p>
        </form>
      </div>
    )
  }

  return (
    <div className="app">

      {/* SIDEBAR */}
      <aside className="sidebar">
        <div className="brand">
          <div className="brand-icon">🔥</div>
          <div>
            <h2>FireGuard</h2>
            <span>IoT Monitoring System</span>
          </div>
        </div>

        <div className="menu-title">MENU</div>

        <nav>
          <a className="menu-item active" href="#dashboard">
            <span>▦</span> Dashboard
          </a>

          <a className="menu-item" href="#devices">
            <span>⚙</span> Điều khiển thiết bị
          </a>

          <a className="menu-item" href="#sensors">
            <span>◉</span> Dữ liệu cảm biến
          </a>

          <a className="menu-item" href="#history">
            <span>◷</span> Lịch sử cảnh báo
          </a>

          <a className="menu-item" href="#attendance">
            <span>▤</span> Lịch sử RFID
          </a>
        </nav>

        <div className="sidebar-bottom">
          <div className="connection">
            <span className="online-dot"></span>
            <div>
              <strong>Firebase RTDB</strong>
              <small>{databaseStatus}</small>
            </div>
          </div>

          <div className="version">FireGuard v1.0</div>
        </div>
      </aside>

      {/* MAIN CONTENT */}
      <main className="main-content">

        {/* HEADER */}
        <header className="topbar" id="dashboard">
          <div>
            <h1>Dashboard</h1>
            <p>Giám sát và quản lý hệ thống báo cháy</p>
          </div>

          <div className="user">
            <div className="avatar">A</div>
            <div>
              <strong>Administrator</strong>
              <small>{user.email || 'Quản trị viên'}</small>
            </div>
            <button
              type="button"
              onClick={handleLogout}
              title="Đăng xuất"
              style={{
                marginLeft: '14px',
                padding: '9px 12px',
                border: '1px solid #e2e8f0',
                borderRadius: '8px',
                background: '#fff',
                color: '#475569',
                cursor: 'pointer'
              }}
            >
              Đăng xuất
            </button>
          </div>
        </header>

        {/* WELCOME */}
        <section className="welcome">
          <div>
            <span className="eyebrow">FIRE MONITORING SYSTEM</span>
            <h2>Xin chào, quản trị viên!</h2>
            <p>Đây là bảng điều khiển trung tâm của hệ thống báo cháy.</p>
          </div>
          <div className="system-status">
            <span className="status-dot" style={{ background: deviceOnline ? '#2ecc71' : '#e74c3c' }}></span>
            {deviceOnline ? 'ESP32 đang trực tuyến' : 'ESP32 ngoại tuyến'}
          </div>
        </section>

        {/* OVERVIEW */}
        <section className="section">
          <div className="section-heading">
            <h2>Tổng quan hệ thống</h2>
            <span>Dữ liệu thời gian thực từ ESP32</span>
          </div>
          <div className="stats-grid">
            <StatCard icon="♨" tone="orange" label="Nồng độ khí gas" note="Cảm biến MQ-2">
              {sensor.gasAnalog} <small>ADC</small>
            </StatCard>
            <StatCard icon="☁" tone="blue" label="Trạng thái khói" note="GPIO 5 - MQ-2 DO">
              <span className={sensor.smoke ? 'danger-text' : 'safe-text'}>{sensor.smoke ? 'Có khói / gas' : 'An toàn'}</span>
            </StatCard>
            <StatCard icon="♨" tone="red" label="Trạng thái lửa" note="GPIO 6 - Flame">
              <span className={sensor.flame ? 'danger-text' : 'safe-text'}>{sensor.flame ? 'Phát hiện lửa' : 'Không phát hiện'}</span>
            </StatCard>
            <StatCard icon="♙" tone="purple" label="Số người bên trong" note="Theo dõi bằng RFID">
              {String(sensor.peopleInside).padStart(2, '0')} <small>người</small>
            </StatCard>
          </div>
        </section>

        {/* DEVICE CONTROL */}
        <section className="section" id="devices">
          <div className="section-heading">
            <h2>Điều khiển thiết bị</h2>
            <span>{deviceOnline ? 'Lệnh gửi thẳng tới ESP32' : 'ESP32 ngoại tuyến - chưa thể điều khiển'}</span>
          </div>

          <div className="control-panel">
            <div className="mode-control">
              <div>
                <strong>Chế độ hoạt động</strong>
                <p>
                  {inAlarm
                    ? 'Đang có báo động: hệ thống tự xử lý, lệnh thủ công bị tạm khóa'
                    : 'Chọn chế độ điều khiển hệ thống'}
                </p>
              </div>
              <div className="mode-buttons">
                <button className={!manual ? 'selected' : ''} disabled={!deviceOnline} onClick={() => changeMode('AUTO')}>AUTO</button>
                <button className={manual ? 'selected' : ''} disabled={!deviceOnline} onClick={() => changeMode('MANUAL')}>MANUAL</button>
              </div>
            </div>

            {commandError && <p role="alert" style={{ color: '#c0392b', fontSize: '12px', margin: '12px 0 0' }}>{commandError}</p>}

            <div className="device-grid" style={{ gridTemplateColumns: 'repeat(auto-fit, minmax(220px, 1fr))' }}>
              <DeviceCard
                icon="💧" title="Máy bơm nước" desc="Thiết bị chữa cháy" on={sensor.pump}
                disabled={!deviceOnline || !manual || inAlarm}
                btnText={!manual ? 'Điều khiển tự động' : sensor.pump ? 'Tắt thiết bị' : 'Bật thiết bị'}
                onClick={() => sendControl({ pump: !sensor.pump })}
              />
              <DeviceCard
                icon="🌀" title="Quạt thông gió" desc="Thiết bị hút khói" on={sensor.fan}
                disabled={!deviceOnline || !manual || inAlarm}
                btnText={!manual ? 'Điều khiển tự động' : sensor.fan ? 'Tắt thiết bị' : 'Bật thiết bị'}
                onClick={() => sendControl({ fan: !sensor.fan })}
              />
              <DeviceCard
                icon="🚪" title="Cửa tự động" desc="Servo cửa thoát hiểm" on={sensor.door}
                onLabel="ĐANG MỞ" offLabel="ĐANG ĐÓNG"
                disabled={!deviceOnline || inAlarm}
                btnText={inAlarm ? 'Giữ mở khi báo động' : sensor.door ? 'Đóng cửa' : 'Mở cửa'}
                onClick={() => sendControl({ door: !sensor.door })}
              />
            </div>
          </div>
        </section>

        {/* SENSOR MONITORING */}
        <section className="section" id="sensors">
          <div className="section-heading">
            <h2>Giám sát cảm biến</h2>
            <span>Cập nhật mỗi 2 giây hoặc ngay khi có thay đổi</span>
          </div>

          <div className="stats-grid sensor-grid">
            <StatCard icon="♨" tone="orange" label="MQ-2 Analog (GPIO 4)" note="Giá trị khí gas">
              {sensor.gasAnalog} <small>ADC</small>
            </StatCard>
            <StatCard icon="⚠" tone="red" label="Trạng thái báo cháy" note="Tổng hợp từ cảm biến">
              <span className={alarmInfo.cls}>{alarmInfo.label}</span>
            </StatCard>
            <StatCard icon="🚪" tone="blue" label="Cửa servo (GPIO 2)" note="Trạng thái thực tế">
              {sensor.door ? 'Đang mở' : 'Đang đóng'}
            </StatCard>
            <StatCard icon="◷" tone="purple" label="Cập nhật gần nhất" note={deviceOnline ? 'Dữ liệu từ ESP32' : 'Chưa nhận được dữ liệu mới'}>
              <span style={{ fontSize: '15px' }}>{sensor.updatedAt ? new Date(sensor.updatedAt).toLocaleTimeString('vi-VN') : '--'}</span>
            </StatCard>
          </div>

          <div className="history-panel gas-chart">
            <div className="section-heading">
              <h2>Biểu đồ khí gas MQ-2</h2>
              <span>30 lần cập nhật gần nhất</span>
            </div>
            <GasChart data={gasHistory} />

            <div className="chart-footer">
              <span>Giá trị ADC (0 - 4095)</span>
              <span>{sensorDataReady ? `Firebase cập nhật: ${formatTime(sensor.updatedAt)}` : 'Chưa nhận được dữ liệu từ Firebase'}</span>
            </div>
          </div>
        </section>

        {/* ALARM HISTORY */}
        <section className="section" id="history">
          <div className="section-heading">
            <h2>Lịch sử cảnh báo</h2>
            <span>8 sự kiện gần nhất</span>
          </div>
          <div className="history-panel">
            {alerts.length === 0 && (
              <div className="history-row">
                <span className="history-icon info">i</span>
                <div><strong>Chưa có cảnh báo nào</strong><p>Sự kiện sẽ hiện tại đây khi ESP32 ghi nhận</p></div>
              </div>
            )}
            {alerts.map((item) => {
              const info = ALARM_INFO[item.type] || ALARM_INFO.SAFE
              return (
                <div className="history-row" key={item.id}>
                  <span className={`history-icon ${info.icon}`}>{item.type === 'SAFE' ? '✓' : '!'}</span>
                  <div>
                    <strong>{info.text}</strong>
                    <p>MQ-2: {item.gasAnalog ?? '--'} ADC</p>
                  </div>
                  <time>{formatTime(item.time)}</time>
                </div>
              )
            })}
          </div>
        </section>

        {/* RFID */}
        <section className="section" id="attendance">
          <div className="section-heading">
            <h2>Lịch sử RFID</h2>
            <span>8 lượt quét gần nhất</span>
          </div>
          <div className="history-panel">
            {rfidLogs.length === 0 && (
              <div className="history-row">
                <span className="history-icon info">R</span>
                <div><strong>Chưa có lượt quét thẻ</strong><p>Quét thẻ tại cửa để ghi nhận vào/ra</p></div>
              </div>
            )}
            {rfidLogs.map((item) => (
              <div className="history-row" key={item.id}>
                <span className={`history-icon ${item.direction === 'VAO' ? 'success' : 'info'}`}>{item.direction === 'VAO' ? '→' : '←'}</span>
                <div>
                  <strong>{item.name || 'Không rõ'}</strong>
                  <p>{item.direction === 'VAO' ? 'Vào khu vực' : 'Ra khỏi khu vực'} · hiện có {item.peopleInside ?? '--'} người</p>
                </div>
                <time>{formatTime(item.time)}</time>
              </div>
            ))}
          </div>
        </section>

        <footer>
          FireGuard IoT System © 2026
          <span>Kết nối thời gian thực qua Firebase</span>
        </footer>

      </main>
    </div>
  )
}


// Style riêng cho màn hình đăng nhập
const loginPageStyle = {
  minHeight: '100vh',
  display: 'flex',
  alignItems: 'center',
  justifyContent: 'center',
  padding: '24px',
  boxSizing: 'border-box',
  background: 'linear-gradient(135deg, #101b32 0%, #1e3558 55%, #713b32 100%)',
  fontFamily: 'Arial, sans-serif'
}

const loginCardStyle = {
  width: '100%',
  maxWidth: '420px',
  boxSizing: 'border-box',
  padding: '38px',
  borderRadius: '18px',
  background: '#ffffff',
  boxShadow: '0 24px 70px rgba(0, 0, 0, 0.25)',
  textAlign: 'center'
}

const loginLabelStyle = {
  display: 'block',
  margin: '16px 0 7px',
  color: '#334155',
  fontSize: '13px',
  fontWeight: 600,
  textAlign: 'left'
}

const loginInputStyle = {
  width: '100%',
  boxSizing: 'border-box',
  padding: '13px 14px',
  border: '1px solid #cbd5e1',
  borderRadius: '9px',
  outline: 'none',
  fontSize: '14px'
}

const loginButtonStyle = {
  width: '100%',
  marginTop: '22px',
  padding: '14px',
  border: 'none',
  borderRadius: '9px',
  background: '#e65335',
  color: '#ffffff',
  fontSize: '14px',
  fontWeight: 700,
  cursor: 'pointer'
}

const loginErrorStyle = {
  marginTop: '14px',
  padding: '11px',
  borderRadius: '8px',
  background: '#fff1f0',
  color: '#c0392b',
  fontSize: '13px',
  textAlign: 'left'
}

export default App