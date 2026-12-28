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
    [T_BYPASS]   = { "BYPASS", "直通", "直通", "バイパス", "바이패스", "BYPASS", "BYPASS", "BYPASS" },
    [T_PROFILE]  = { "PROFILE", "演算法", "算法", "プロファイル", "프로필", "PROFIL", "PROFIL", "PERFIL" },
    [T_VOLUME]   = { "VOLUME", "音量", "音量", "音量", "음량", "LAUTSTÄRKE", "VOLUME", "VOLUMEN" },
    [T_MUTE]     = { "Mute", "靜音", "静音", "ミュート", "음소거", "Stumm", "Muet", "Silencio" },

    [T_MAIN]     = { "Main", "主頁", "主页", "メイン", "메인", "Start", "Accueil", "Inicio" },
    [T_TUNE]     = { "Tune", "調整", "调整", "調整", "조정", "Klang", "Réglages", "Ajustes" },
    [T_LANGUAGE] = { "LANGUAGE", "語言", "语言", "言語", "언어", "SPRACHE", "LANGUE", "IDIOMA" },
    [T_COLOR]    = { "COLOR", "配色", "配色", "配色", "색상", "FARBE", "COULEUR", "COLOR" },

    [T_THEME_0]     = { "Teal", "青綠", "青绿", "青緑", "청록", "Türkis", "Turquoise", "Turquesa" },
    [T_THEME_0 + 1] = { "Blue", "藍色", "蓝色", "青", "파랑", "Blau", "Bleu", "Azul" },
    [T_THEME_0 + 2] = { "Violet", "紫色", "紫色", "紫", "보라", "Violett", "Violet", "Violeta" },
    [T_THEME_0 + 3] = { "Green", "綠色", "绿色", "緑", "초록", "Grün", "Vert", "Verde" },
    [T_THEME_0 + 4] = { "Black & White", "黑白", "黑白", "白黒", "흑백", "Schwarz-Weiß", "Noir et blanc", "Blanco y negro" },
    [T_THEME_0 + 5] = { "Light", "淺色", "浅色", "ライト", "라이트", "Hell", "Clair", "Claro" },

    [T_PROFILE_0]     = { "Natural", "自然", "自然", "ナチュラル", "내추럴", "Natürlich", "Naturel", "Natural" },
    [T_PROFILE_0 + 1] = { "Music", "音樂", "音乐", "音楽", "음악", "Musik", "Musique", "Música" },
    [T_PROFILE_0 + 2] = { "Measured", "實測", "实测", "実測", "실측", "Gemessen", "Mesuré", "Medido" },
    [T_PROFILE_0 + 3] = { "Large Ear", "大耳廓", "大耳廓", "大きい耳", "큰 귀", "Großes Ohr", "Grande oreille", "Oreja grande" },
    [T_PROFILE_0 + 4] = { "HD Std", "HD 標準", "HD 标准", "HD 標準", "HD 표준", "HD Std", "HD Std", "HD Estándar" },
    [T_PROFILE_0 + 5] = { "HD Large", "HD 大耳", "HD 大耳", "HD 大耳", "HD 큰 귀", "HD Groß", "HD Grande", "HD Grande" },
    [T_PROFILE_0 + 6] = { "Spherical", "球形頭", "球形头", "球体", "구형", "Kugel", "Sphérique", "Esférico" },
    [T_PROFILE_0 + 7] = { "Over-Ear", "耳罩式", "头戴式", "オーバーイヤー", "오버이어", "Over-Ear", "Over-Ear", "Over-Ear" },

    [T_ROOM]       = { "ROOM", "房間", "房间", "部屋", "공간", "RAUM", "PIÈCE", "SALA" },
    [T_ROOM_0]     = { "Off", "關閉", "关闭", "オフ", "끄기", "Aus", "Aucune", "Ninguna" },
    [T_ROOM_0 + 1] = { "Studio", "錄音室", "录音室", "スタジオ", "스튜디오", "Studio", "Studio", "Estudio" },
    [T_ROOM_0 + 2] = { "Cinema", "電影院", "电影院", "映画館", "영화관", "Kino", "Cinéma", "Cine" },
    [T_ROOM_0 + 3] = { "Hall", "音樂廳", "音乐厅", "ホール", "콘서트홀", "Saal", "Concert", "Auditorio" },

    [T_AMBIENCE] = { "Room ambience", "房間殘響", "房间混响", "部屋の響き", "공간 울림", "Raumhall", "Ambiance de la pièce", "Ambiente de sala" },
    [T_HEAD]     = { "Head size", "頭圍", "头围", "頭囲", "머리 둘레", "Kopfumfang", "Tour de tête", "Contorno de cabeza" },
    [T_WIDTH]    = { "Stereo width", "立體聲寬度", "立体声宽度", "ステレオ幅", "스테레오 폭", "Stereobreite", "Largeur stéréo", "Amplitud estéreo" },
    [T_CENTER]   = { "Center", "中置", "中置", "センター", "센터", "Center", "Centre", "Central" },
    [T_SURROUND] = { "Surround", "環繞", "环绕", "サラウンド", "서라운드", "Surround", "Surround", "Envolvente" },
    [T_LFE]      = { "Subwoofer", "重低音", "重低音", "サブウーファー", "서브우퍼", "Subwoofer", "Caisson de basses", "Subwoofer" },
    [T_BASS]     = { "Bass", "低音", "低音", "低音", "저음", "Bässe", "Graves", "Graves" },
    [T_TREBLE]   = { "Treble", "高音", "高音", "高音", "고음", "Höhen", "Aigus", "Agudos" },
    [T_RESET]    = { "Reset tuning", "重設調整", "重置调整", "調整をリセット", "조정 초기화", "Klang zurücksetzen", "Réinitialiser les réglages", "Restablecer ajustes" },

    [T_SWITCHING] = { "Switching to %s...", "切換到 %s...", "切换到 %s...", "%s に切替中...", "%s 전환 중...", "Wechsel zu %s...", "Passage en %s...", "Cambiando a %s..." },
    [T_NO_USB]    = { "USB not connected", "USB 未連接", "USB 未连接", "USB 未接続", "USB 연결 안 됨", "USB nicht verbunden", "USB non connecté", "USB no conectado" },
    [T_NEED_HS]   = { "Needs USB 2.0 HS port", "需要 USB 2.0 高速埠", "需要 USB 2.0 高速端口", "USB 2.0 HS 端子が必要", "USB 2.0 HS 포트 필요", "USB-2.0-HS-Port nötig", "Port USB 2.0 HS requis", "Requiere USB 2.0 HS" },
    [T_MUTED_PC]  = { "Muted by computer", "電腦已靜音", "电脑已静音", "PC でミュート中", "컴퓨터에서 음소거", "Vom PC stummgeschaltet", "Muet (ordinateur)", "Silenciado en el PC" },
    [T_PLAYING]   = { "Playing", "播放中", "播放中", "再生中", "재생 중", "Wiedergabe", "Lecture", "Reproduciendo" },
    [T_READY]     = { "Ready", "就緒", "就绪", "準備完了", "준비됨", "Bereit", "Prêt", "Listo" },

    [T_DRIFT]    = { "drift %d ppm", "時脈差 %d ppm", "时钟差 %d ppm", "クロック差 %d ppm", "클럭 차 %d ppm", "Drift %d ppm", "dérive %d ppm", "deriva %d ppm" },
    [T_LIMITER]  = { "limiter -%d.%d dB", "限幅 -%d.%d dB", "限幅 -%d.%d dB", "リミッター -%d.%d dB", "리미터 -%d.%d dB", "Limiter -%d.%d dB", "limiteur -%d.%d dB", "limitador -%d.%d dB" },
    [T_DROPOUTS] = { "dropouts %u", "斷音 %u", "断音 %u", "音切れ %u", "끊김 %u", "Aussetzer %u", "coupures %u", "cortes %u" },
};

const char *ui_text(uint32_t lang, uint32_t id)
{
    return id < T_COUNT ? s_text[id][lang < LANG_COUNT ? lang : LANG_EN] : "";
}
