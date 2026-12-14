/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _WIN32
#include <dirent.h>
#include <strings.h>
#endif
#include "bgi/arcread.h"
#include "bgi/codec.h"
#include "bgi/gfx/bmpops.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/mobile_viewport.h"
#include "bgi/os.h"
#include "bgi/subahibi_install.h"

/* Native launchers share the Japanese copy, selected by the imported
 * installation rather than the operating system's display language. */
static const MobileLabel_t japaneseSetup[] = {
    {"Game Setup", "ゲームセットアップ"},
    {"Version", "バージョン"},
    {"Build", "ビルド"},
    {"Required files found", "ゲームファイルを確認しました"},
    {"Required files found.", "ゲームファイルを確認しました。"},
    {"Game copy needs attention", "ゲームファイルを確認してください"},
    {"Japanese Full Voice HD", "フルボイスHD版（日本語）"},
    {"Original Japanese text. Add the English FVHD patch files to the installation and replace the game folder to play in English.", "日本語版のオリジナルデータを使用します。"},
    {"Start", "開始"},
    {"Play", "開始"},
    {"Check files", "ファイルを確認"},
    {"Check again", "再確認"},
    {"Import game folder", "ゲームフォルダーを読み込む"},
    {"Import Game ZIP", "ゲームのZIPを読み込む"},
    {"Install from PC", "パソコンからインストール"},
    {"Copy address", "アドレスをコピー"},
    {"Address copied.", "アドレスをコピーしました。"},
    {"Open this address on a computer connected to the same Wi-Fi network.", "同じWi-Fiに接続したパソコンのブラウザーで、このアドレスを開いてください。"},
    {"Waiting for your PC…", "パソコンからの接続を待っています…"},
    {"Starting the local transfer…", "ローカル転送を開始しています…"},
    {"Connect your phone to Wi-Fi, then try again.", "スマートフォンをWi-Fiに接続してから、もう一度お試しください。"},
    {"Import complete. You can delete the downloaded ZIP.", "読み込みが完了しました。ダウンロードしたZIPは削除できます。"},
    {"Import complete. Keep the ZIP to review skipped saves.", "読み込みが完了しました。読み込めなかったセーブデータを確認するため、ZIPは残してください。"},
    {"Included FVHD saves or progress imported.", "同梱されていたフルボイスHD版のセーブデータまたは進行状況を読み込みました。"},
    {"Existing saves and progress were kept. Use Save Transfers to review any files that were skipped.", "既存のセーブデータと進行状況は保持されました。読み込めなかったファイルはセーブデータ管理で確認してください。"},
    {"No ZIP selected.", "ZIPが選択されていません。"},
    {"Cancelling the copy…", "コピーを中止しています…"},
    {"Copy cancelled.", "コピーを中止しました。"},
    {"Copy cancelled. The current game copy was kept.", "コピーを中止しました。現在のゲームデータは保持されました。"},
    {"Wi-Fi transfer complete. You can start the game.", "Wi-Fi転送が完了しました。ゲームを開始できます。"},
    {"Download the ZIP to your device and select the local copy.", "ZIPを端末にダウンロードしてから、そのファイルを選んでください。"},
    {"There is insufficient storage for the installation.", "インストールに必要な空き容量が足りません。"},
    {"Import failed.", "読み込みに失敗しました。"},
    {"Windows saves and progress were imported.", "Windows版のセーブデータと進行状況を読み込みました。"},
    {"Some Windows saves or progress could not be imported. Keep the source and use Save Transfers to review them.", "一部のWindows版セーブデータまたは進行状況を読み込めませんでした。元のファイルを残し、セーブデータ管理で確認してください。"},
    {"The current game copy was kept.", "現在のゲームデータは保持されました。"},
    {"The Wi-Fi transfer timed out. Start a new transfer and try again.", "Wi-Fi転送がタイムアウトしました。転送を開始し直してください。"},
    {"Subahibi no longer has access to that file. Choose it again.", "そのファイルにアクセスできなくなりました。もう一度選んでください。"},
    {"Replace game folder", "ゲームフォルダーを変更"},
    {"Choose replacement", "フォルダーを選択"},
    {"Cancel import", "読み込みを中止"},
    {"Continue", "続ける"},
    {"Advanced transfer", "詳細な転送方法"},
    {"Open this address on your computer while both devices are on the same Wi-Fi network.", "両方の端末を同じWi-Fiに接続し、パソコンのブラウザーでこのアドレスを開いてください。"},
    {"Address copied", "アドレスをコピーしました"},
    {"Starting Wi-Fi transfer…", "Wi-Fi転送を開始しています…"},
    {"Transfer complete. You can play now.", "転送が完了しました。ゲームを開始できます。"},
    {"Could not start the Wi-Fi transfer.", "Wi-Fi転送を開始できませんでした。"},
    {"Could not start the Wi-Fi transfer. Check Local Network access in Settings.", "Wi-Fi転送を開始できませんでした。「設定」でローカルネットワークへのアクセス許可を確認してください。"},
    {"Connect your phone to Wi-Fi and start a new transfer.", "スマートフォンをWi-Fiに接続し、転送を開始し直してください。"},
    {"The Wi-Fi transfer was interrupted.", "Wi-Fi転送が中断されました。"},
    {"A game file has an unsupported path.", "使えない名前またはパスのゲームファイルがあります。"},
    {"Game files have duplicate names or conflicting capitalization.", "同じ名前、または大文字と小文字だけが異なるゲームファイルがあります。"},
    {"The installation contains too many files or exceeds the size limit.", "ファイル数または展開後の容量が上限を超えています。"},
    {"The ZIP is incomplete or uses an unsupported format.", "ZIPが不完全か、対応していない形式です。"},
    {"A game ZIP cannot contain linked files.", "リンクを含むZIPは読み込めません。"},
    {"Try again", "再試行"},
    {"Fonts (optional)", "フォント（任意）"},
    {"Font options", "フォントの設定"},
    {"Choose dialogue font", "本文フォントを選ぶ"},
    {"Choose save dates font", "セーブ日時のフォントを選ぶ"},
    {"Dialogue font", "本文フォント"},
    {"Save dates", "セーブ日時"},
    {"Use device fonts", "端末のフォントを使用"},
    {"Use default fonts", "既定のフォントを使用"},
    {"From game files", "ゲーム付属"},
    {"Device font", "端末のフォント"},
    {"Imported font", "読み込み済み"},
    {"Using device fonts.", "端末のフォントを使用します。"},
    {"Using default fonts.", "既定のフォントを使用します。"},
    {"Dialogue font imported.", "本文フォントを読み込みました。"},
    {"Updating fonts…", "フォントを更新中…"},
    {"Cancel", "取消"},
    {"The system file picker is unavailable.", "ファイル選択画面を開けませんでした。"},
    {"Choose a readable TrueType, OpenType, or TrueType Collection font.", "読み込み可能な TrueType、OpenType、または TrueType コレクションを選んでください。"},
    {"Choose a font file under 64 MB.", "64 MB 以下のフォントファイルを選んでください。"},
    {"The selected font could not be opened.", "選んだフォントを開けませんでした。"},
    {"The font could not be saved.", "フォントを保存できませんでした。"},
    {"Checking game files…", "ゲームファイルを確認中…"},
    {"Checking game files. Please try Start again in a moment.", "ゲームファイルを確認中です。しばらくしてから開始してください。"},
    {"Checking the copied game files…", "コピーしたゲームファイルを確認中…"},
    {"Copying and checking game files…", "ゲームファイルをコピーして確認中…"},
    {"Copying and checking the replacement. The current game stays installed until the new copy is verified.", "新しいゲームデータを確認中です。確認が終わるまで現在のデータは保持されます。"},
    {"Finishing the save transfer…", "セーブデータを転送中…"},
    {"Game files", "ゲームファイル"},
    {"Game files ready", "ゲームファイルの準備ができました"},
    {"Game files not found", "ゲームファイルが見つかりません"},
    {"Install game files", "ゲームファイルの読み込み"},
    {"Choose game folder", "ゲームフォルダーを選ぶ"},
    {"Choose files from your original game folder.", "元のゲームフォルダーのファイルを選んでください。"},
    {"Installation needs attention", "ゲームファイルを確認してください"},
    {"Selected game folder is missing", "選んだゲームフォルダーが見つかりません"},
    {"Restore that folder in Files or choose another installation.", "「ファイル」でフォルダーを戻すか、別のフォルダーを選んでください。"},
    {"Choose your game folder in Files. Subahibi validates an independent copy before making it active.", "「ファイル」でゲームフォルダーを選んでください。コピーを確認してから使用します。"},
    {"The validated app copy is ready. You can remove the original transfer if you no longer need it elsewhere.", "アプリ内のコピーの準備ができました。転送元のデータが不要な場合は削除できます。"},
    {"Replace the imported game copy?", "読み込んだゲームデータを置き換えますか？"},
    {"The current game copy stays available unless the replacement passes validation. Saves and preferences are stored separately.", "新しいデータの確認が終わるまで現在のデータは保持されます。セーブと設定は別に保存されます。"},
    {"Importing game files", "ゲームファイルを読み込み中"},
    {"Local network transfer for original archives", "ローカルネットワークでゲームファイルを転送"},
    {"Network transfer saves files into Game.", "転送したファイルは Game フォルダーに保存されます。"},
    {"Tap to advance. Tap with two fingers for the menu. Choose the long-press action in Controls.", "タップで読み進めます。2本指でタップするとメニューが開きます。長押しの動作は操作設定で変更できます。"},
};

const char* Subahibi_JapaneseSetupText(const char* text)
{
    for(size_t i = 0; i < BGI_COUNTOF(japaneseSetup); ++i)
        if(strcmp(text, japaneseSetup[i].en) == 0)
            return japaneseSetup[i].ja;
    return text;
}

static const unsigned int steamArchives[] = {
    1000, 1101, 1900, 1999, 2100, 2101, 2910, 2920, 2930, 2931, 2940, 2980,
    2989, 2990, 2991, 2994, 2996, 2999, 3800, 3810, 3820, 4010, 4020, 4030,
    4035, 4040, 4050, 4060, 4070, 4075, 4080, 4090, 4095, 5000, 5010,
};

static const char* const fvhdArchives[] = {
    "data01101.arc", "data01102.arc", "data01201.arc", "data01301.arc", "data01401.arc",
    "data01501.arc", "data01601.arc", "data01701.arc", "data01801.arc", "data01900.arc",
    "data01999.arc", "data02100.arc", "data02101.arc", "data02910.arc", "data02920.arc",
    "data02921.arc", "data02930.arc", "data02931.arc", "data02932.arc", "data02940.arc",
    "data02980.arc", "data02989.arc", "data02990.arc", "data02995.arc", "data02996.arc",
    "data02997.arc", "data02999.arc", "data03100.arc", "data03800.arc", "data03810.arc",
    "data03820.arc", "data04010.arc", "data04011.arc", "data04012.arc", "data04013.arc",
    "data04020.arc", "data04030.arc", "data04035.arc", "data04040.arc", "data04050.arc",
    "data04060.arc", "data04070.arc", "data04075.arc", "data04080.arc", "data04090.arc",
    "data04095.arc", "data05000.arc", "data05010.arc",
};

const char* Subahibi_FvhdArchiveName(unsigned int index)
{
    return index < BGI_COUNTOF(fvhdArchives) ? fvhdArchives[index] : NULL;
}

/* New archives have no clean length. The title archive has the same length
 * in both distributions, so it is checked separately by its content. */
static const struct { unsigned int number, clean, full; } fullContent[] = {
    {1101, 223601, 223730}, {1102, 0, 252147}, {1201, 0, 676780},
    {1301, 0, 410075}, {1401, 0, 326217}, {1501, 0, 105399},
    {1601, 0, 123560}, {1701, 0, 60936}, {1900, 27439, 253816},
    {1999, 17038, 17012}, {2921, 0, 24186884}, {2931, 7807624, 90967798},
    {2992, 0, 2638147}, {2996, 5571992, 9156717},
};

static FILE* OpenResource(const char* folder, const char* name)
{
    char path[4096];
    int length = snprintf(path, sizeof path, "%s/%s", folder, name);
    FILE* file;
    if(length < 0 || (size_t)length >= sizeof path)
        return NULL;
    file = OS_NativeOpen(path, "rb");
#ifndef _WIN32
    if(!file)
    {
        DIR* directory = opendir(folder);
        struct dirent* entry;
        if(!directory)
            return NULL;
        while((entry = readdir(directory)) != NULL)
        {
            if(strcasecmp(entry->d_name, name) == 0)
            {
                length = snprintf(path, sizeof path, "%s/%s", folder, entry->d_name);
                if(length >= 0 && (size_t)length < sizeof path)
                    file = OS_NativeOpen(path, "rb");
                break;
            }
        }
        closedir(directory);
    }
#endif
    return file;
}

static uint32_t ReadLE32(const uint8_t* data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
        ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static uint64_t Fingerprint(FILE* file, size_t size)
{
    uint8_t buffer[4096];
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    size_t i;
    if(size > sizeof buffer || fread(buffer, 1, size, file) != size)
        return 0;
    for(i = 0; i < size; i++)
        hash = (hash ^ buffer[i]) * UINT64_C(0x100000001b3);
    return hash;
}

/* Return zero for a missing archive and -1 for a damaged one. Read only the
 * index and, when requested, the named entry's stored bytes. */
static long InspectArchive(const char* folder, const char* name, const char* entry,
                           uint64_t* fingerprint)
{
    FILE* archive = OpenResource(folder, name);
    uint8_t header[16], record[128];
    long length;
    uint32_t count, i, start, storedOffset = 0, storedSize = 0;
    if(!archive)
        return 0;
    if(fseek(archive, 0, SEEK_END) != 0 || (length = ftell(archive)) < 16 ||
        fseek(archive, 0, SEEK_SET) != 0 || fread(header, 1, sizeof header, archive) != sizeof header ||
        memcmp(header, "BURIKO ARC20", 12) != 0)
        goto damaged;
    count = ReadLE32(header + 12);
    if(!count || count > 65536 || (start = 16 + 128 * count) > (unsigned long)length)
        goto damaged;
    for(i = 0; i < count; i++)
    {
        uint32_t offset, size;
        if(fread(record, 1, sizeof record, archive) != sizeof record)
            goto damaged;
        offset = ReadLE32(record + 96);
        size = ReadLE32(record + 100);
        if((uint64_t)start + offset + size > (unsigned long)length)
            goto damaged;
        if(entry && memcmp(record, entry, strlen(entry) + 1) == 0)
        {
            storedOffset = start + offset;
            storedSize = size;
        }
    }
    if(storedSize && fseek(archive, (long)storedOffset, SEEK_SET) == 0)
        *fingerprint = Fingerprint(archive, storedSize);
    fclose(archive);
    return length;

damaged:
    fclose(archive);
    return -1;
}

SubahibiSteamInstall_t Subahibi_InspectSteam(const char* folder)
{
    uint64_t boot = 0, title = 0;
    char name[16];
    size_t i;
    int clean, full;
    if(!folder || InspectArchive(folder, "system.arc", "ipl._bp", &boot) <= 0 ||
        boot != UINT64_C(0x42e8ca1e2e116955))
        return SUBAHIBI_STEAM_UNRECOGNIZED;
    if(InspectArchive(folder, "sysgrp.arc", NULL, NULL) <= 0 ||
        InspectArchive(folder, "sysprg.arc", NULL, NULL) <= 0)
        return SUBAHIBI_STEAM_INCOMPLETE;

    for(i = 0; i < BGI_COUNTOF(steamArchives); i++)
    {
        snprintf(name, sizeof name, "data%05u.arc", steamArchives[i]);
        if(InspectArchive(folder, name, NULL, NULL) <= 0)
            return SUBAHIBI_STEAM_INCOMPLETE;
    }

    InspectArchive(folder, "data01000.arc", "yuzu_2g", &title);
    clean = title == UINT64_C(0x7c831a82ba109106);
    full = title == UINT64_C(0x8e2b0addc37f773d);
    for(i = 0; i < BGI_COUNTOF(fullContent); i++)
    {
        long size;
        snprintf(name, sizeof name, "data%05u.arc", fullContent[i].number);
        size = InspectArchive(folder, name, NULL, NULL);
        clean = clean && size == (long)fullContent[i].clean;
        full = full && size == (long)fullContent[i].full;
    }
    if(full)
        return SUBAHIBI_STEAM_FULL;
    if(clean)
        return SUBAHIBI_STEAM_CLEAN;
    return SUBAHIBI_STEAM_INCOMPLETE;
}

int Subahibi_HasKnownFvhdBootstrap(const char* folder)
{
    uint64_t boot = 0;
    return folder && InspectArchive(folder, "system.arc", "ipl._bp", &boot) > 0 &&
        boot == UINT64_C(0x0c7ea2f7e48e8791);
}

const char* Subahibi_SteamSaveProfile(SubahibiSteamInstall_t installation)
{
    if(installation == SUBAHIBI_STEAM_CLEAN)
        return "steam-en";
    if(installation == SUBAHIBI_STEAM_FULL)
        return "steam-full-en";
    return NULL;
}

enum { SETUP_ART_W = 1280, SETUP_ART_H = 960, SETUP_MAX_IMAGE = 16 + SETUP_ART_W * SETUP_ART_H * 4 };

static uint8_t* ReadSetupImage(const char* folder, const char* archiveName, const char* entryName)
{
    FILE* file = OpenResource(folder, archiveName);
    ArcRead_t* archive = file ? ArcRead_OpenFile(file, archiveName) : NULL;
    if(!archive)
        return NULL;

    const ArcEntry_t* entry = ArcRead_Find(archive, entryName);
    uint8_t* stored = NULL;
    uint32_t size = 0;
    if(entry && entry->size >= sizeof(DscHeader_t) && entry->size <= SETUP_MAX_IMAGE &&
        fseek(file, (long)entry->offset, SEEK_SET) == 0)
    {
        stored = malloc(entry->size);
        if(stored && fread(stored, 1, entry->size, file) == entry->size)
            size = entry->size;
    }
    ArcRead_Close(archive);

    uint32_t capacity = 16 + SETUP_ART_W * SETUP_ART_H * 3;
    uint8_t* image = NULL;
    if(size >= sizeof(CbgHeader_t) && BGI_IsCbg(stored) &&
        ReadLE32(stored + 16) == (SETUP_ART_H << 16 | SETUP_ART_W) && ReadLE32(stored + 20) == 24)
    {
        image = malloc(capacity);
        if(image && BGI_CbgDecodeSized(stored, size, image) != 0)
        {
            free(image);
            image = NULL;
        }
    }
    else if(size && BGI_IsDsc(stored) && BGI_DscOutSize(stored) == capacity)
    {
        image = malloc(capacity);
        if(image && BGI_DscDecodeSized(stored, size, image) != capacity)
        {
            free(image);
            image = NULL;
        }
    }
    free(stored);

    if(image && (ReadLE32(image) != (SETUP_ART_H << 16 | SETUP_ART_W) || ReadLE32(image + 4) != 24))
    {
        free(image);
        image = NULL;
    }
    return image;
}

int Subahibi_SetupArtwork(const char* folder, uint32_t* pixels, int width, int height)
{
    if(!folder || !pixels || width <= 0 || height <= 0 || width > SETUP_ART_W || height > SETUP_ART_H)
        return 0;

    uint8_t* sky = ReadSetupImage(folder, "data02910.arc", "bg1015a");
    if(!sky)
        return 0;

    for(int y = 0; y < height; ++y)
        for(int x = 0; x < width; ++x)
        {
            const uint8_t* color = sky + 16 + ((y * SETUP_ART_H / height) * SETUP_ART_W + x * SETUP_ART_W / width) * 3;
            pixels[y * width + x] = 0xff000000u | (uint32_t)color[2] << 16 | (uint32_t)color[1] << 8 | color[0];
        }
    free(sky);
    return 1;
}

int Subahibi_SetupLogo(const char* folder, int steam, uint32_t* pixels, int width, int height)
{
    if(!folder || !pixels || width <= 0 || height <= 0 || width > SETUP_ART_W || height > SETUP_ART_H)
        return 0;

    uint8_t* image = ReadSetupImage(folder, "sysgrp.arc", steam ? "SGTitle990000" : "SGTitle990100");
    if(!image)
        return 0;

    Bmp_t frame = {image + 16, SETUP_ART_W * 3, SETUP_ART_W, SETUP_ART_H, PM_RGB32, 3};
    Bmp_t logo = {0};
    int ready = steam ? ActionMenu_ExtractSteamTitleLogo(&logo, &frame, (Rect_t){140, 92, 1136, 430}) :
        SettingsPanel_ExtractFvhdTitleLogo(&logo, &frame);
    if(ready)
    {
        memset(pixels, 0, (size_t)width * height * sizeof *pixels);
        MobileViewport_t box = MobileViewport_Fit(logo.w, logo.h, (MobileViewport_t){0, 0, width, height});
        for(int y = 0; y < box.height; ++y)
        {
            const uint32_t* row = (const uint32_t*)(logo.pixels + (y * logo.h / box.height) * logo.pitch);
            for(int x = 0; x < box.width; ++x)
                pixels[(box.y + y) * width + box.x + x] = row[x * logo.w / box.width];
        }
        Bmp_Free(&logo);
    }
    free(image);
    return ready;
}
