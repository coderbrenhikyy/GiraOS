#pragma once
#include "device_class.hpp"
// Aplicativos do GiraOS Elite 1.0: identificadores, metadados (icone, cores,
// tamanho padrao) e a interface comum dos apps nativos.
#include "widgets.hpp"
#include "../kernel/vfs.hpp"
#include "../kernel/system.hpp"
#include "../kernel/console.hpp"
#include "../kernel/kmath.hpp"
#include "../kernel/heap.hpp"

// Area de transferencia compartilhada entre os apps (texto UTF-8).
inline kbuf& clipboard() {
    static kbuf c{};
    return c;
}

// Caminho VFS -> relativo ao volume de boot. /disco/x -> [giraos_disk/]x;
// /usuarios/x -> [giraos_disk/]usuarios/x (FS-02). Rejeita '..' e '.'; nada sai de giraos_disk/.
inline bool boot_rel_path(const BootInfo* info, const char* path, char* rel, size_t cap) {
    const char* tail; bool usr = false;
    if (kstd::starts_with(path, "/disco/")) tail = path + 7;
    else if (kstd::starts_with(path, "/usuarios/")) { tail = path + 10; usr = true; }
    else return false;
    if (!*tail) return false;
    for (const char* p = tail; *p; ) {
        const char* e = p;
        while (*e && *e != '/') ++e;
        size_t l = static_cast<size_t>(e - p);
        if (*p == '\\' || (l == 2 && p[0] == '.' && p[1] == '.') || (l == 1 && p[0] == '.')) return false;
        for (const char* c = p; c < e; ++c) if (*c == '\\') return false;
        p = *e ? e + 1 : e;
    }
    kstd::strcpy_safe(rel, info->disk_from_subdir ? "giraos_disk/" : "", cap);
    if (usr) kstd::strcat_safe(rel, "usuarios/", cap);
    kstd::strcat_safe(rel, tail, cap);
    return true;
}

// Persistencia: arquivos sob /disco e /usuarios podem ser gravados de volta no volume de
// boot quando o firmware permite (modo firmware UEFI). Retorna true se gravou.
inline bool persist_to_boot_volume(OmniFS& fs, const BootInfo* info, int node) {
    if (!info || !hal::can_write_boot_volume() || !fs.is_valid(node)) return false;
    char path[256];
    fs.build_path(node, path, sizeof(path));
    char rel[300];
    if (!boot_rel_path(info, path, rel, sizeof(rel))) return false;
    const OmniNode& n = fs.node(node);
    return hal::write_boot_file(rel, n.content, static_cast<size_t>(n.size_bytes));
}

// Persiste bytes diretamente sob o diretorio relativo do volume de boot (ex.: "imagens", "desenho_1.png").
inline bool persist_bytes_to_boot_volume(const BootInfo* info, const char* subdir, const char* name, const void* data, size_t size) {
    if (!info || !hal::can_write_boot_volume() || !name || !*name) return false;
    char rel[300];
    kstd::strcpy_safe(rel, info->disk_from_subdir ? "giraos_disk/" : "", sizeof(rel));
    if (subdir && *subdir) {
        kstd::strcat_safe(rel, subdir, sizeof(rel));
        size_t rl = kstd::strlen(rel);
        if (rl && rel[rl - 1] != '/') kstd::strcat_safe(rel, "/", sizeof(rel));
    }
    kstd::strcat_safe(rel, name, sizeof(rel));
    return hal::write_boot_file(rel, data, size);
}

// Remove um arquivo correspondente sob /disco/... no volume de boot quando gravavel.
inline bool delete_from_boot_volume(const BootInfo* info, const char* vfs_path) {
    if (!info || !hal::can_write_boot_volume() || !vfs_path) return false;
    char rel[300];
    if (!boot_rel_path(info, vfs_path, rel, sizeof(rel))) return false;
    return hal::delete_boot_file(rel);
}

enum WinId : uint8_t {
    WIN_EXPLORER = 0, WIN_TASKS = 1, WIN_TERMINAL = 2, WIN_IDE = 3, WIN_PLAYER = 4,
    WIN_SETTINGS = 5, WIN_CALC = 6, WIN_NOTES = 7, WIN_CALENDAR = 8, WIN_PAINT = 9,
    WIN_IMAGES = 10, WIN_BROWSER = 11, WIN_GAME = 12, WIN_ABOUT = 13,
    WIN_FORMA = 14, WIN_REVELA = 15, WIN_LUME = 16, WIN_CAMERA = 17, WIN_STUDIO = 18, WIN_PLATFORM = 19, WIN_USAGE = 20, WIN_INSTALLER = 21, WIN_CONNECT = 22,
    WIN_VEDITOR = 23, WIN_PHOTO_EDITOR = 24,
    WIN_CLIMA = 25, WIN_CONTATOS = 26, WIN_TELEFONE = 27, WIN_MENSAGENS = 28, WIN_LANTERNA = 29, WIN_ANCORAGEM = 30,   // v2.6
    WIN_CLAUDE = 31,                                                                        // v4.8 Assistente (IA)
    WIN_COUNT = 32
};

struct AppInfo {
    const char* name;        // nome curto (dock, Iniciar)
    const char* title;       // titulo da janela
    const char* keywords;    // busca universal
    uint16_t    icon;
    Color       top, bottom; // degrade do icone
    int16_t     w, h;        // tamanho padrao a 100%
};

inline const AppInfo& app_info(int id) {
    static constexpr AppInfo APPS[WIN_COUNT] = {
        {"Arquivos", "Arquivos", "explorador pastas gerenciador files arquivos disco", gfont::ICON_FOLDER, {96, 176, 255, 255}, {22, 104, 232, 255}, 900, 560},
        {"Monitor", "Monitor do Sistema", "tarefas processos cpu memoria desempenho task manager", gfont::ICON_CHIP, {96, 224, 150, 255}, {22, 150, 92, 255}, 760, 520},
        {"Terminal", "Terminal — GiraShell", "shell console comandos bash prompt", gfont::ICON_TERMINAL, {84, 84, 96, 255}, {24, 24, 30, 255}, 760, 460},
        {"GiraStudio", "GiraStudio — IDE", "ide codigo programar compilar editor c python javascript", gfont::ICON_CODE, {126, 116, 255, 255}, {64, 56, 214, 255}, 1180, 720},
        {"Música", "Música", "musica player audio mp3 flac ogg tocar som equalizador", gfont::ICON_MUSIC, {255, 112, 150, 255}, {228, 40, 92, 255}, 1020, 660},
        {"Configurações", "Configurações", "configuracoes ajustes preferencias tema papel parede rede som teclado", gfont::ICON_SETTINGS, {176, 176, 186, 255}, {98, 98, 112, 255}, 880, 600},
        {"Calculadora", "Calculadora", "calculadora conta matematica calc", gfont::ICON_CALCULATOR, {255, 184, 64, 255}, {240, 118, 20, 255}, 340, 520},
        {"Notas", "Notas", "notas texto editor bloco anotacoes", gfont::ICON_NOTE, {255, 222, 96, 255}, {244, 168, 28, 255}, 760, 520},
        {"Calendário", "Calendário", "calendario data agenda relogio dia mes", gfont::ICON_CALENDAR, {255, 106, 96, 255}, {222, 48, 52, 255}, 760, 560},
        {"Desenho", "Desenho", "desenho pintura paint pincel arte", gfont::ICON_PALETTE, {204, 124, 255, 255}, {132, 60, 232, 255}, 900, 620},
        {"Imagens", "Imagens", "imagens fotos visualizador bmp ppm png galeria", gfont::ICON_IMAGE, {96, 214, 232, 255}, {22, 140, 192, 255}, 820, 580},
        {"Navegador", "Navegador Gira", "navegador web internet html browser site", gfont::ICON_GLOBE, {104, 204, 255, 255}, {40, 110, 240, 255}, 1060, 680},
        {"Jogos", "Jogos — Serpente", "jogo jogos serpente cobra arcade diversao", gfont::ICON_GAME, {156, 224, 84, 255}, {60, 160, 44, 255}, 620, 560},
        {"Sobre", "Sobre o GiraOS", "sobre sistema versao hardware informacoes", gfont::ICON_INFO, {124, 134, 156, 255}, {62, 66, 84, 255}, 560, 520},
        {"Forma 3D", "Forma 3D — Modelagem", "3d modelagem modelo render blender malha cubo esfera obj", gfont::ICON_CUBE, {255, 170, 90, 255}, {232, 92, 36, 255}, 1240, 760},
        {"Revela", "Revela — Vídeo e Cor", "video edicao editor mp4 h264 mov montagem corte transicao trilha audio cor color grading pelicula filme kodak resolve premiere lut", gfont::ICON_FILM, {90, 90, 110, 255}, {20, 20, 28, 255}, 1280, 780},
        {"Lume", "Lume — Revelação de fotos", "fotos foto revelar revelacao lightroom editor edicao lente helios petzval bokeh desfoque filme kodak portra predefinicoes exportar jpeg",
         gfont::ICON_APERTURE, {255, 196, 92, 255}, {214, 84, 40, 255}, 1280, 800},
        {"Câmera", "Câmera", "camera fotografar foto retrato noite hdr astrofotografia iso obturador temporizador", gfont::ICON_CAMERA, {130, 130, 142, 255}, {36, 36, 44, 255}, 1180, 760},
        {"Estúdio", "Estúdio — criação musical", "musica estudio compor daw piano roll sequenciador sintetizador trautonio bateria mixer wav", gfont::ICON_PIANO, {255, 140, 200, 255}, {150, 60, 220, 255}, 1240, 760},
        {"Pipo", "Pipo e o Vale dos Ventos", "jogo plataforma pipo pular aventura 2.5d fases", gfont::ICON_GAMEPAD, {120, 220, 255, 255}, {40, 120, 230, 255}, 1100, 640},
        {"Tempo de uso", "Tempo de uso e companheiro", "tempo de uso bem-estar limite pausa ganso companheiro gaspar mascote", gfont::ICON_HOURGLASS, {140, 230, 190, 255}, {30, 150, 120, 255}, 820, 680},
        {"Instalar SO", "Instalar GiraOS Elite", "instalar instalador disco ssd nvme sata gpt fat32 efi setup", gfont::ICON_DOWNLOAD, {88, 190, 255, 255}, {28, 92, 224, 255}, 980, 660},
        {"Conectividade", "Central de Conectividade", "bateria energia wifi wi-fi rede bluetooth radio fm am estacao icecast tv televisao iptv canal hls m3u sintonizador",
         gfont::ICON_WIFI, {120, 200, 255, 255}, {60, 90, 230, 255}, 1180, 760},
        {"Editor de Vídeo", "Editor de Vídeo", "video edicao editor montagem multicam cor grading exportar mp4", gfont::ICON_FILM, {74, 127, 165, 255}, {30, 52, 68, 255}, 1280, 780},
        {"Editor de Foto", "Editor de Foto", "foto edicao editor revelacao cor upscaling retoque", gfont::ICON_IMAGE, {150, 150, 160, 255}, {60, 60, 70, 255}, 1280, 780},
        {"Clima", "Clima — Fusão GiraOS", "clima tempo previsao chuva temperatura alerta inmet vento umidade meteorologia", gfont::ICON_WEATHER, {110, 190, 255, 255}, {30, 100, 220, 255}, 1060, 720},
        {"Contatos", "Contatos", "contatos agenda pessoas telefone email icloud google carddav vcard csv importar exportar", gfont::ICON_CONTACTS, {255, 170, 110, 255}, {226, 96, 50, 255}, 940, 640},
        {"Telefone", "Telefone", "telefone ligar chamada discador teclado historico ussd recarga saldo", gfont::ICON_PHONE, {110, 230, 140, 255}, {30, 170, 80, 255}, 760, 680},
        {"Mensagens", "Mensagens", "mensagens sms rcs chat conversa texto giralink", gfont::ICON_MESSAGE, {120, 230, 150, 255}, {36, 160, 90, 255}, 980, 680},
        {"Lanterna", "Lanterna", "lanterna luz flash led sos estroboscopio", gfont::ICON_FLASHLIGHT, {255, 220, 120, 255}, {230, 150, 30, 255}, 560, 600},
        {"Ancoragem", "Ancoragem e Roteador", "hotspot roteador ancoragem compartilhar internet tethering usb bluetooth wifi dados moveis 4g 5g operadora chip", gfont::ICON_HOTSPOT, {150, 140, 255, 255}, {80, 60, 220, 255}, 980, 680},
        {"Assistente", "Assistente — IA", "assistente ia inteligencia artificial claude gemini groq chatgpt chat conversa ajuda openai mistral ollama api", gfont::ICON_STAR, {176, 140, 255, 255}, {96, 72, 232, 255}, 1000, 700},
    };
    return APPS[(id >= 0 && id < WIN_COUNT) ? id : 0];
}

// Servicos do desktop que os apps podem pedir.
class DeskServices {
public:
    virtual void notify(const char* title, const char* msg, Tone tone = Tone::NORMAL) = 0;
    virtual void open_app(int id) = 0;
    virtual void open_file(int node) = 0;
    virtual void apply_appearance() = 0;     // tema/destaque/papel de parede mudaram
    virtual void request_redraw() = 0;
    // v1.3: rotacao da tela (quartos de volta no sentido horario).
    virtual bool rotate_screen(int quarter_turns) = 0;
    virtual int  screen_rotation() const = 0;
    // v4.5 a11y: maior escala manual (1=100% .. 4=200%) que esta tela comporta sem cortar
    // (regra do Windows: a area logica resultante precisa ter ao menos 1024x576).
    virtual int  max_ui_scale() const { return 4; }
    // v4.6: abre a tela dedicada de Wi-Fi (0) ou Bluetooth (1) em tela cheia.
    // Padrao sem efeito: quem nao tem tela propria simplesmente nao abre nada.
    virtual void open_net_page(int /*which*/) {}
    // v4.8 (Assistente): abre o endereco no Navegador; roda UMA linha no GiraShell e captura a saida.
    virtual void open_url(const char* /*url*/) {}
    virtual bool run_shell(const char* /*line*/, kbuf& /*out*/) { return false; }
    virtual bool shell_is_alias(const char* /*name*/) { return false; }
protected:
    ~DeskServices() = default;
};

struct AppEnv {
    OmniFS*         fs = nullptr;
    Settings*       settings = nullptr;
    SystemStats*    stats = nullptr;
    const BootInfo* info = nullptr;
    DeskServices*   desk = nullptr;
};

inline int32_t app_ctrl(int app, int32_t ctrl) { return (app << 16) | (ctrl & 0xFFFF); }

// Interface dos apps nativos.
class App {
public:
    virtual void attach(const AppEnv& env) { env_ = env; }
    virtual void render(Ui& ui, Rect body, bool focused) = 0;
    virtual bool key(const InputEvent&) { return false; }
    virtual void click(int32_t ctrl, int32_t mx, int32_t my) { (void)ctrl; (void)mx; (void)my; }
    // Arrasto/movimento dentro do corpo da janela (pintura, sliders).
    virtual void pointer(int32_t mx, int32_t my, uint8_t buttons, bool down, bool up) { (void)mx; (void)my; (void)buttons; (void)down; (void)up; }
    virtual void wheel(int32_t delta) { (void)delta; }
    // Roda com o controle do app sob o cursor (-1 = nenhum): permite rolar o painel certo.
    virtual void wheel_ctrl(int32_t delta, int32_t ctrl) { (void)ctrl; wheel(delta); }
    // true = o app recebe tambem o arrasto com o botao direito (pointer com buttons & 2).
    virtual bool wants_right() const { return false; }
    virtual bool wants_key_up() const { return false; }   // jogos: recebe tambem "tecla solta" (InputEvent::released)
    virtual bool animating() const { return false; }
    virtual void tick(uint64_t now_ms) { (void)now_ms; }
    virtual void on_open() {}
    // Abre um arquivo (Imagens, Notas...). false = tipo nao suportado.
    virtual bool open_node(int node) { (void)node; return false; }
protected:
    ~App() = default;
    void redraw() const { if (env_.desk) env_.desk->request_redraw(); }
    AppEnv env_{};
};

