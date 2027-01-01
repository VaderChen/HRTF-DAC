#include "ui_text.h"

// 欄位順序同 ui_lang_t：English, 繁體中文, 简体中文, 日本語, 한국어, Deutsch, Français, Español
static const char *const s_text[T_COUNT][LANG_COUNT] = {
    [T_LANG_NAME] = { "English", "繁體中文", "简体中文", "日本語", "한국어", "Deutsch", "Français", "Español" },

    [T_INPUT]    = { "%s INPUT", "%s 輸入", "%s 输入", "%s 入力", "%s 입력", "%s EINGANG", "%s ENTRÉE", "%s ENTRADA" },
    [T_TOP]      = { "TOP", "天花板", "天花板", "天井", "천장", "OBEN", "HAUT", "TECHO" },
    [T_OUTPUT]   = { "OUTPUT", "輸出", "输出", "出力", "출력", "AUSGANG", "SORTIE", "SALIDA" },
    [T_VIS_SPECTRUM] = { "SPECTRUM", "頻譜", "频谱", "スペクトラム", "스펙트럼", "SPEKTRUM", "SPECTRE", "ESPECTRO" },
    [T_VIS_WAVE]     = { "WAVEFORM", "波形", "波形", "波形", "파형", "WELLENFORM", "FORME D'ONDE", "FORMA DE ONDA" },
    [T_VIS_FIELD]    = { "SOUND FIELD", "聲場", "声场", "音場", "음장", "KLANGFELD", "CHAMP SONORE", "CAMPO SONORO" },
    [T_VIS_PHASE]    = { "STEREO PHASE", "立體聲相位", "立体声相位", "ステレオ位相", "스테레오 위상", "STEREOPHASE", "PHASE STÉRÉO", "FASE ESTÉREO" },
    [T_VIS_CASSETTE] = { "CASSETTE", "錄音帶", "磁带", "カセットテープ", "카세트테이프", "KASSETTE", "CASSETTE", "CASETE" },
    [T_VIS_VINYL]    = { "VINYL", "黑膠唱片", "黑胶唱片", "レコード", "바이닐", "SCHALLPLATTE", "VINYLE", "VINILO" },
    [T_MODE]     = { "MODE", "模式", "模式", "モード", "모드", "MODUS", "MODE", "MODO" },
    [T_BYPASS]   = { "BYPASS", "直通", "直通", "バイパス", "바이패스", "BYPASS", "BYPASS", "BYPASS" },
    [T_STEREO]   = { "Stereo", "立體聲", "立体声", "ステレオ", "스테레오", "Stereo", "Stéréo", "Estéreo" },
    [T_PROFILE]  = { "PROFILE", "演算法", "算法", "プロファイル", "프로필", "PROFIL", "PROFIL", "PERFIL" },
    [T_VOLUME]   = { "VOLUME", "音量", "音量", "音量", "음량", "LAUTSTÄRKE", "VOLUME", "VOLUMEN" },
    [T_MUTE]     = { "Mute", "靜音", "静音", "ミュート", "음소거", "Stumm", "Muet", "Silencio" },

    [T_MAIN]     = { "Main", "主頁", "主页", "メイン", "메인", "Start", "Accueil", "Inicio" },
    [T_TUNE]     = { "Tune", "調整", "调整", "調整", "조정", "Klang", "Réglages", "Ajustes" },
    [T_LANGUAGE] = { "LANGUAGE", "語言", "语言", "言語", "언어", "SPRACHE", "LANGUE", "IDIOMA" },
    [T_COLOR]    = { "COLOR", "配色", "配色", "配色", "색상", "FARBE", "COULEUR", "COLOR" },
    [T_ROTATION] = { "ROTATION", "畫面旋轉", "屏幕旋转", "画面の回転", "화면 회전", "DREHUNG", "ROTATION", "ROTACIÓN" },
    [T_ROT_STD]  = { "Standard", "標準", "标准", "標準", "표준", "Standard", "Standard", "Estándar" },
    [T_BRIGHTNESS] = { "BRIGHTNESS", "亮度", "亮度", "明るさ", "밝기", "HELLIGKEIT", "LUMINOSITÉ", "BRILLO" },

    [T_OUT_RATE]   = { "OUTPUT SAMPLE RATE", "輸出取樣率", "输出采样率", "出力サンプルレート", "출력 샘플 레이트", "AUSGABE-ABTASTRATE", "FRÉQUENCE DE SORTIE", "FRECUENCIA DE SALIDA" },
    [T_BOOST]      = { "DIGITAL GAIN (reduces dynamic range)", "數位增益（開啟會降低動態範圍）", "数字增益（开启会降低动态范围）", "デジタルゲイン（ダイナミックレンジ縮小）", "디지털 게인 (켜면 다이내믹 레인지 감소)", "DIGITAL-GAIN (verringert die Dynamik)", "GAIN NUMÉRIQUE (réduit la dynamique)", "GANANCIA DIGITAL (reduce la dinámica)" },
    [T_ORIGINAL]   = { "Original", "原始", "原始", "オリジナル", "원본", "Original", "Original", "Original" },
    [T_SYNC]       = { "USB CLOCK SYNC", "USB 時脈配合", "USB 时钟配合", "USB クロック同期", "USB 클럭 동기", "USB-TAKTABGLEICH", "SYNCHRO D'HORLOGE USB", "SINCRONÍA DE RELOJ USB" },
    [T_SYNC_0]     = { "Every 1 ms", "每 1 毫秒", "每 1 毫秒", "1 ms ごと", "1 ms마다", "Alle 1 ms", "Toutes les 1 ms", "Cada 1 ms" },
    [T_SYNC_0 + 1] = { "Every 4 ms", "每 4 毫秒", "每 4 毫秒", "4 ms ごと", "4 ms마다", "Alle 4 ms", "Toutes les 4 ms", "Cada 4 ms" },
    [T_SYNC_0 + 2] = { "Off", "取消", "取消", "オフ", "끄기", "Aus", "Désactivée", "Desactivada" },
    [T_AUTO]       = { "Auto", "自動", "自动", "自動", "자동", "Auto", "Auto", "Auto" },
    [T_RATE_X2]    = { "2x", "2 倍", "2 倍", "2 倍", "2배", "2-fach", "2x", "2x" },
    [T_RATE_X4]    = { "4x", "4 倍", "4 倍", "4 倍", "4배", "4-fach", "4x", "4x" },

    [T_THEME_0]     = { "Bright", "明亮", "明亮", "ブライト", "밝음", "Hell", "Lumineux", "Luminoso" },
    [T_THEME_0 + 1] = { "Natural", "自然", "自然", "ナチュラル", "자연", "Natur", "Nature", "Natural" },
    [T_THEME_0 + 2] = { "Deep", "深邃", "深邃", "ディープ", "깊은", "Tief", "Profond", "Profundo" },
    [T_THEME_0 + 3] = { "Cozy", "舒適", "舒适", "やすらぎ", "편안한", "Sanft", "Doux", "Suave" },
    [T_THEME_0 + 4] = { "Neon", "霓虹", "霓虹", "ネオン", "네온", "Neon", "Néon", "Neón" },
    [T_THEME_0 + 5] = { "Geek", "極客", "极客", "ギーク", "긱", "Geek", "Geek", "Geek" },

    [T_PROFILE_0]     = { "Natural", "自然", "自然", "ナチュラル", "내추럴", "Natürlich", "Naturel", "Natural" },
    [T_PROFILE_0 + 1] = { "Music", "音樂", "音乐", "音楽", "음악", "Musik", "Musique", "Música" },
    [T_PROFILE_0 + 2] = { "Measured", "實測", "实测", "実測", "실측", "Gemessen", "Mesuré", "Medido" },
    [T_PROFILE_0 + 3] = { "Large Ear", "大耳廓", "大耳廓", "大きい耳", "큰 귀", "Großes Ohr", "Grande oreille", "Oreja grande" },
    [T_PROFILE_0 + 4] = { "HD Std", "HD 標準", "HD 标准", "HD 標準", "HD 표준", "HD Std", "HD Std", "HD Estándar" },
    [T_PROFILE_0 + 5] = { "HD Large", "HD 大耳", "HD 大耳", "HD 大耳", "HD 큰 귀", "HD Groß", "HD Grande", "HD Grande" },
    [T_PROFILE_0 + 6] = { "Spherical", "球形頭", "球形头", "球体", "구형", "Kugel", "Sphérique", "Esférico" },
    [T_PROFILE_0 + 7] = { "For Over-Ear", "耳罩式專用", "头戴式专用", "耳覆い型専用", "오버이어 전용", "Für Over-Ear", "Pour Over-Ear", "Para Over-Ear" },

    [T_ROOM]       = { "ROOM", "房間", "房间", "部屋", "공간", "RAUM", "PIÈCE", "SALA" },
    [T_ROOM_0]     = { "Off", "關閉", "关闭", "オフ", "끄기", "Aus", "Aucune", "Ninguna" },
    [T_ROOM_0 + 1] = { "Studio", "錄音室", "录音室", "スタジオ", "스튜디오", "Studio", "Studio", "Estudio" },
    [T_ROOM_0 + 2] = { "Cinema", "電影院", "电影院", "映画館", "영화관", "Kino", "Cinéma", "Cine" },
    [T_ROOM_0 + 3] = { "Hall", "音樂廳", "音乐厅", "ホール", "콘서트홀", "Saal", "Concert", "Auditorio" },

    [T_AMBIENCE] = { "Room ambience", "房間殘響", "房间混响", "部屋の響き", "공간 울림", "Raumhall", "Ambiance de la pièce", "Ambiente de sala" },
    [T_HEAD]     = { "Head size", "頭圍", "头围", "頭囲", "머리 둘레", "Kopfumfang", "Tour de tête", "Contorno de cabeza" },
    [T_HEIGHT]   = { "Front height", "前方高度", "前方高度", "前方の高さ", "전면 높이", "Höhe vorn", "Hauteur avant", "Altura frontal" },
    [T_WIDTH]    = { "Stereo width", "立體聲寬度", "立体声宽度", "ステレオ幅", "스테레오 폭", "Stereobreite", "Largeur stéréo", "Amplitud estéreo" },
    [T_CENTER]   = { "Center", "中置", "中置", "センター", "센터", "Center", "Centre", "Central" },
    [T_SURROUND] = { "Surround", "環繞", "环绕", "サラウンド", "서라운드", "Surround", "Surround", "Envolvente" },
    [T_LFE]      = { "Subwoofer", "重低音", "重低音", "サブウーファー", "서브우퍼", "Subwoofer", "Caisson de basses", "Subwoofer" },
    [T_BASS]     = { "Bass", "低音", "低音", "低音", "저음", "Bässe", "Graves", "Graves" },
    [T_TREBLE]   = { "Treble", "高音", "高音", "高音", "고음", "Höhen", "Aigus", "Agudos" },
    [T_RESET]    = { "Reset tuning", "重設調整", "重置调整", "調整をリセット", "조정 초기화", "Klang zurücksetzen", "Réinitialiser les réglages", "Restablecer ajustes" },

    [T_SWITCHING] = { "Switching to %s...", "切換到 %s...", "切换到 %s...", "%s に切替中...", "%s 전환 중...", "Wechsel zu %s...", "Passage en %s...", "Cambiando a %s..." },
    [T_NO_USB]    = { "USB not connected", "USB 未連接", "USB 未连接", "USB 未接続", "USB 연결 안 됨", "USB nicht verbunden", "USB non connecté", "USB no conectado" },
    [T_NO_WIFI]   = { "Wi-Fi not connected", "Wi-Fi 未連接", "Wi-Fi 未连接", "Wi-Fi 未接続", "Wi-Fi 연결 안 됨", "WLAN nicht verbunden", "Wi-Fi non connecté", "Wi-Fi no conectado" },
    [T_NEED_HS]   = { "Needs USB 2.0 HS port", "需要 USB 2.0 高速埠", "需要 USB 2.0 高速端口", "USB 2.0 HS 端子が必要", "USB 2.0 HS 포트 필요", "USB-2.0-HS-Port nötig", "Port USB 2.0 HS requis", "Requiere USB 2.0 HS" },
    [T_MUTED_PC]  = { "Muted by computer", "電腦已靜音", "电脑已静音", "PC でミュート中", "컴퓨터에서 음소거", "Vom PC stummgeschaltet", "Muet (ordinateur)", "Silenciado en el PC" },

    [T_DRIFT]    = { "drift %+04d ppm", "時脈差 %+04d ppm", "时钟差 %+04d ppm", "クロック差 %+04d ppm", "클럭 차 %+04d ppm", "Drift %+04d ppm", "dérive %+04d ppm", "deriva %+04d ppm" },
    [T_LIMITER]  = { "limiter -%d.%d dB", "限幅 -%d.%d dB", "限幅 -%d.%d dB", "リミッター -%d.%d dB", "리미터 -%d.%d dB", "Limiter -%d.%d dB", "limiteur -%d.%d dB", "limitador -%d.%d dB" },
    [T_DROPOUTS] = { "dropouts %02u", "斷音 %02u", "断音 %02u", "音切れ %02u", "끊김 %02u", "Aussetzer %02u", "coupures %02u", "cortes %02u" },

    [T_WIFI_SETUP]      = { "Connect to Wi-Fi", "連接 Wi-Fi", "连接 Wi-Fi", "Wi-Fi に接続", "Wi-Fi 연결", "Mit WLAN verbinden", "Connexion au Wi-Fi", "Conectar a Wi-Fi" },
    [T_WIFI_SCAN]       = { "Scan with your phone or join this network. A setup page opens (http://192.168.4.1).", "用手機掃描，或手動加入這個網路，就會開啟設定頁 (http://192.168.4.1)", "用手机扫描，或手动加入此网络，即可打开设置页 (http://192.168.4.1)", "スマホで読み取るか、このネットワークに接続すると設定ページが開きます (http://192.168.4.1)", "휴대폰으로 스캔하거나 이 네트워크에 연결하면 설정 페이지가 열립니다 (http://192.168.4.1)", "Mit dem Handy scannen oder diesem Netzwerk beitreten. Die Einrichtungsseite öffnet sich (http://192.168.4.1).", "Scannez avec votre téléphone ou rejoignez ce réseau. La page de configuration s'ouvre (http://192.168.4.1).", "Escanea con el móvil o conéctate a esta red. Se abrirá la página de configuración:\nhttp://192.168.4.1" },
    [T_WIFI_FAILED]     = { "Could not connect. Check the password and try again.", "連不上，請確認密碼後再試一次", "无法连接，请确认密码后重试", "接続できません。\nパスワードを確認してください", "연결할 수 없습니다. 비밀번호를 확인하고 다시 시도하세요", "Keine Verbindung. Passwort prüfen und erneut versuchen.", "Connexion impossible. Vérifiez le mot de passe et réessayez.", "No se pudo conectar. Revisa la contraseña e inténtalo de nuevo." },
    [T_WIFI_NETWORK]    = { "Network", "網路", "网络", "ネットワーク", "네트워크", "Netzwerk", "Réseau", "Red" },
    [T_WIFI_PASSWORD]   = { "Password", "密碼", "密码", "パスワード", "비밀번호", "Passwort", "Mot de passe", "Contraseña" },
    [T_WIFI_CONNECTING] = { "Connecting to Wi-Fi...", "正在連接 Wi-Fi...", "正在连接 Wi-Fi...", "Wi-Fi に接続中...", "Wi-Fi 연결 중...", "WLAN wird verbunden...", "Connexion au Wi-Fi...", "Conectando a Wi-Fi..." },
    [T_WIFI_CONNECTED]  = { "Wi-Fi connected", "Wi-Fi 已連接", "Wi-Fi 已连接", "Wi-Fi 接続済み", "Wi-Fi 연결됨", "WLAN verbunden", "Wi-Fi connecté", "Wi-Fi conectado" },
    [T_WIFI_CHOOSE]     = { "In AirPlay on your iPhone or Mac, choose\n%s", "在 iPhone 或 Mac 的 AirPlay 選擇 %s", "在 iPhone 或 Mac 的 AirPlay 选择 %s", "iPhone または Mac の AirPlay で選択：\n%s", "iPhone 또는 Mac의 AirPlay에서 %s 선택", "Auf iPhone oder Mac in AirPlay auswählen:\n%s", "Dans AirPlay sur iPhone ou Mac, choisissez\n%s", "En tu iPhone o Mac, elige en AirPlay:\n%s" },
    [T_WIFI_NO_RADIO]   = { "Wi-Fi module not responding", "Wi-Fi 模組沒有回應", "Wi-Fi 模块没有响应", "Wi-Fi モジュールが応答しません", "Wi-Fi 모듈이 응답하지 않습니다", "WLAN-Modul antwortet nicht", "Le module Wi-Fi ne répond pas", "El módulo Wi-Fi no responde" },
    [T_WIFI_RESTART]    = { "Unplug the power, then plug it back in.\nUSB audio still works.", "請拔掉電源，重新接上後再試。\nUSB 播放不受影響", "请拔掉电源，重新接上后再试。\nUSB 播放不受影响", "電源を入れ直して、もう一度お試しください\nUSB 再生は使えます", "전원을 뺐다가 다시 연결한 후 시도하세요.\nUSB 재생은 계속 사용할 수 있습니다", "Strom trennen, wieder anschließen und erneut versuchen.\nUSB-Audio funktioniert weiterhin.", "Débranchez puis rebranchez l'alimentation et réessayez.\nL'audio USB fonctionne toujours.", "Desconecta la alimentación, vuelve a conectarla e inténtalo de nuevo.\nEl audio USB sigue funcionando." },
};

const char *ui_text(uint32_t lang, uint32_t id)
{
    return id < T_COUNT ? s_text[id][lang < LANG_COUNT ? lang : LANG_EN] : "";
}
