#include "example_world.h"
#include "example_chat.h"
#include "example_album.h"
#include "example_image.h"
#include "example_portrait.h"
#include "cJSON.h"
#include "chat_font.h"
#include "character_cache.h"
#include "character_ui_art.h"
#include "lv_vendor.h"
#include "receiver_http.h"
#include "tal_api.h"
#include "tal_kv.h"
#include "world_art.h"
#include "world_materials.h"
#include "world_sync.h"

/* Read LittleFS allocation and file sizes under the KV lock. */
void tal_kv_log_world_usage(void);

#define MATERIALS_PER_PAGE 8
#define MATERIAL_ENTRIES (WORLD_MATERIAL_LIMIT + EXAMPLE_ALBUM_MAX_PHOTOS)
#define NO_CELL WORLD_CELL_COUNT
#define SPRITE_CONTENT_EDGE (WORLD_SPRITE_EDGE - 2)
#define ANIM_PERIOD_MS 500
#define CARD_PORTRAIT_TIMEOUT_MS 1200

#define INK 0x33271F
#define WOOD 0x694832
#define LINEN 0xF1DEAA
#define FRAME 0x412D25
#define HUD_BG 0x282820
#define MATERIAL_HIGHLIGHT 0xFFE39B
#define CHAT_HIGHLIGHT 0xA6F2DD

LV_FONT_DECLARE(world_card_font)

typedef struct {
    WORLD_SPRITE_T sprites[MATERIALS_PER_PAGE];
    bool ready[MATERIALS_PER_PAGE];
    EXAMPLE_ALBUM_PHOTO_T entries[MATERIAL_ENTRIES];
    uint8_t available[MATERIAL_ENTRIES + WORLD_ASSET_COUNT];
    unsigned recent_count;
    unsigned count;
    unsigned page;
} WORLD_TRAY_T;

typedef struct {
    lv_obj_t *home;
    lv_obj_t *screen;
    lv_obj_t *map;
    lv_obj_t *player_image;
    lv_obj_t *cursor;
    lv_obj_t *page_number;
    lv_obj_t *empty;
    lv_obj_t *put;
    lv_obj_t *chat;
    lv_obj_t *recall;
    lv_obj_t *delete_material;
    lv_obj_t *prev;
    lv_obj_t *next;
    lv_obj_t *card;
    lv_obj_t *card_portrait;
    lv_obj_t *card_portrait_status;
    lv_obj_t *card_title;
    lv_obj_t *card_body;
    lv_obj_t *card_message;
    lv_obj_t *card_chat;
    lv_obj_t *slots[MATERIALS_PER_PAGE];
    lv_obj_t *thumbs[MATERIALS_PER_PAGE];
    lv_obj_t *placed[WORLD_CELL_COUNT];
    lv_image_dsc_t background;
    lv_image_dsc_t grass_background;
    lv_image_dsc_t player[WORLD_DIRECTION_COUNT];
    lv_image_dsc_t assets[WORLD_ASSET_COUNT][WORLD_SPRITE_FRAME_COUNT];
    lv_image_dsc_t thumb_images[MATERIALS_PER_PAGE];
    EXAMPLE_PORTRAIT_T *portrait;
    lv_timer_t *anim_timer;
    uint16_t *farm_pixels;
    uint16_t grass_pixels[WORLD_TILE_EDGE * WORLD_TILE_EDGE];
    WORLD_PLAYER_FRAME_T player_pixels[WORLD_DIRECTION_COUNT];
    WORLD_SAVE_T save;
    WORLD_TRAY_T tray;
    WORLD_SPRITE_T selected_sprite;
    char selection[ALBUM_FILENAME_MAX_LEN + 1];
    char selected_character_id[CHARACTER_ID_LEN + 1];
    char card_character_id[CHARACTER_ID_LEN + 1];
    CHAT_CARD card_details;
    bool card_profile_local;
    bool card_profile_pending;
    unsigned position;
    unsigned anim_frame;
    unsigned card_slot;
    bool selected_recent;
    WORLD_DIRECTION_E facing;
    lv_display_rotation_t original_rotation;
    WORLD_SCHEDULE_CB schedule;
    bool busy;
    bool storage_ready;
} WORLD_T;

/* LVGL callbacks own movement and selection. The action task handles disk and image work. */
static WORLD_T *s_world;

static lv_image_dsc_t image_source(const void *data, unsigned w, unsigned h, lv_color_format_t color)
{
    unsigned stride = w * (color == LV_COLOR_FORMAT_ARGB8888 ? 4U : 2U);
    return (lv_image_dsc_t){
        .header = {
            .magic = LV_IMAGE_HEADER_MAGIC, .cf = color, .w = w, .h = h, .stride = stride,
        },
        .data = data, .data_size = stride * h,
    };
}

static unsigned front_cell(const WORLD_T *world)
{
    static const int8_t dx[] = {0, 0, -1, 1};
    static const int8_t dy[] = {-1, 1, 0, 0};
    int x = (int)(world->position % WORLD_COLS) + dx[world->facing];
    int y = (int)(world->position / WORLD_COLS) + dy[world->facing];
    return x >= 0 && x < WORLD_COLS && y >= 0 && y < WORLD_ROWS
               ? (unsigned)(y * WORLD_COLS + x)
               : NO_CELL;
}

static bool occupied(const WORLD_T *world, unsigned cell)
{
    return cell < WORLD_CELL_COUNT && world->save.cells[cell] != 0;
}

static unsigned chat_slot(const WORLD_T *world, unsigned cell)
{
    if (!occupied(world, cell)) return 0;
    unsigned slot = world->save.cells[cell];
    return world->save.character_ids[slot - 1][0] != '\0' ? slot : 0;
}

static void move_to_cell(lv_obj_t *obj, unsigned cell)
{
    lv_obj_set_pos(obj, (cell % WORLD_COLS) * WORLD_TILE_EDGE, (cell / WORLD_COLS) * WORLD_TILE_EDGE);
}

static void set_enabled(lv_obj_t *button, bool enabled)
{
    if (enabled) {
        lv_obj_remove_state(button, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(button, LV_STATE_DISABLED);
    }
}

static void show_error(const char *text)
{
    lv_obj_t *message = lv_msgbox_create(NULL);
    lv_msgbox_add_title(message, "World");
    lv_msgbox_add_text(message, text);
    lv_msgbox_add_close_button(message);
}

static void change_view(WORLD_T *world)
{
    unsigned target = front_cell(world);
    bool has_placement = occupied(world, target);
    bool can_put = world->storage_ready && world->selection[0] != '\0' &&
                   !has_placement && world_cell_can_place(target);
    bool can_chat = chat_slot(world, target) != 0;
    set_enabled(world->put, can_put);
    set_enabled(world->chat, can_chat);
    set_enabled(world->recall, world->storage_ready && has_placement);
    set_enabled(world->delete_material, world->storage_ready && world->selected_character_id[0] != '\0');
    if (lv_image_get_src(world->player_image) != &world->player[world->facing]) {
        lv_image_set_src(world->player_image, &world->player[world->facing]);
    }
    move_to_cell(world->player_image, world->position);
    if (target == NO_CELL) {
        lv_obj_add_flag(world->cursor, LV_OBJ_FLAG_HIDDEN);
    } else {
        uint32_t color = LINEN;
        if (can_chat) color = CHAT_HIGHLIGHT;
        else if (can_put) color = MATERIAL_HIGHLIGHT;
        else if (has_placement) color = 0xFFD08A;
        lv_obj_set_style_border_color(world->cursor, lv_color_hex(color), 0);
        lv_obj_set_style_border_opa(world->cursor, can_chat || can_put || has_placement
                                    ? LV_OPA_COVER : LV_OPA_60, 0);
        move_to_cell(world->cursor, target);
        lv_obj_remove_flag(world->cursor, LV_OBJ_FLAG_HIDDEN);
    }
}

static void move_cb(lv_event_t *event)
{
    WORLD_T *world = s_world;
    if (world->busy) {
        return;
    }
    world->facing = (WORLD_DIRECTION_E)(uintptr_t)lv_event_get_user_data(event);
    unsigned target = front_cell(world);
    if (world_cell_can_walk(target) && !occupied(world, target)) {
        world->position = target;
    }
    change_view(world);
    if (world->storage_ready) world_sync_pose(world->position, world->facing);
}

static void command_cb(lv_event_t *event)
{
    WORLD_T *world = s_world;
    if (!world->busy) {
        WORLD_COMMAND_E command = (WORLD_COMMAND_E)(uintptr_t)lv_event_get_user_data(event);
        world->busy = world->schedule(command);
    }
}

static unsigned material_entry(const WORLD_TRAY_T *tray, unsigned slot)
{
    return tray->available[tray->page * MATERIALS_PER_PAGE + slot];
}

static const char *material_name(const WORLD_T *world, unsigned slot)
{
    unsigned entry = material_entry(&world->tray, slot);
    if (entry >= MATERIAL_ENTRIES) return world->save.character_ids[entry - MATERIAL_ENTRIES];
    return world->tray.entries[entry].name;
}

static void show_selection(WORLD_T *world)
{
    bool selection_visible = false;
    for (unsigned i = 0; i < MATERIALS_PER_PAGE; ++i) {
        unsigned index = world->tray.page * MATERIALS_PER_PAGE + i;
        bool selected = index < world->tray.count && world->tray.ready[i] &&
                        strcmp(world->selection, material_name(world, i)) == 0;
        if (selected) {
            world->selected_sprite = world->tray.sprites[i];
            world->selected_recent = world->tray.available[index] < world->tray.recent_count;
        }
        selection_visible |= selected;
        lv_obj_set_style_border_width(world->slots[i], selected ? 2 : 1, 0);
        lv_obj_set_style_border_color(world->slots[i], lv_color_hex(selected ? MATERIAL_HIGHLIGHT : 0x8E7960), 0);
        lv_obj_set_style_bg_color(world->slots[i], lv_color_hex(selected ? 0x765736 : 0x463A2E), 0);
    }
    if (!selection_visible) {
        world->selection[0] = '\0';
        world->selected_character_id[0] = '\0';
        world->selected_recent = false;
    }
}

static void material_character_id(const char *name, char id[CHARACTER_ID_LEN + 1])
{
    id[0] = '\0';
    if (strncmp(name, "c_", 2) != 0) return;
    const char *start = name + 2;
    const char *suffix = strrchr(start, '.');
    if (!suffix || strcmp(suffix, ".png") != 0 || suffix == start || suffix - start > CHARACTER_ID_LEN) return;
    size_t length = (size_t)(suffix - start);
    memcpy(id, start, length);
    id[length] = '\0';
    if (!character_id_valid(id)) id[0] = '\0';
}

static void select_cb(lv_event_t *event)
{
    WORLD_T *world = s_world;
    unsigned slot = (unsigned)(uintptr_t)lv_event_get_user_data(event);
    if (world->busy || !world->tray.ready[slot]) {
        return;
    }
    const char *name = material_name(world, slot);
    snprintf(world->selection, sizeof(world->selection), "%s", name);
    if (material_entry(&world->tray, slot) >= MATERIAL_ENTRIES) {
        strcpy(world->selected_character_id, name);
    } else {
        material_character_id(name, world->selected_character_id);
    }
    show_selection(world);
    change_view(world);
}

static lv_obj_t *panel(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

static lv_obj_t *caption(lv_obj_t *parent, const char *text, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_label_set_text(label, text);
    return label;
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, int x, int y, int w, int h,
                        lv_event_cb_t cb, unsigned argument)
{
    lv_obj_t *obj = panel(parent, x, y, w, h, WOOD);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(obj, 5, 0);
    lv_obj_set_style_border_width(obj, 1, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(0xA77D50), 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(0xAD7E4B), LV_STATE_PRESSED);
    lv_obj_set_style_opa(obj, LV_OPA_50, LV_STATE_DISABLED);
    if (text != NULL) {
        lv_obj_center(caption(obj, text, 0xFFF1C8));
    }
    lv_obj_add_event_cb(obj, cb, LV_EVENT_CLICKED, (void *)(uintptr_t)argument);
    return obj;
}

static lv_obj_t *pixel_image(lv_obj_t *parent)
{
    lv_obj_t *image = lv_image_create(parent);
    lv_obj_remove_flag(image, LV_OBJ_FLAG_CLICKABLE);
    lv_image_set_antialias(image, false);
    lv_image_set_pivot(image, 0, 0);
    lv_image_set_scale(image, LV_SCALE_NONE);
    return image;
}

static lv_obj_t *overlay_button(lv_obj_t *parent, const char *text, int x, int y, int w, int h,
                                lv_event_cb_t cb, unsigned argument)
{
    lv_obj_t *obj = button(parent, text, x, y, w, h, cb, argument);
    lv_obj_set_style_bg_color(obj, lv_color_hex(HUD_BG), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_80, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(0xE9D9AE), 0);
    lv_obj_set_style_border_opa(obj, LV_OPA_50, 0);
    return obj;
}

static void close_card(WORLD_T *world)
{
    lv_obj_delete(world->card);
    world->card = world->card_portrait = world->card_portrait_status = world->card_title =
        world->card_body = world->card_message = world->card_chat = NULL;
    example_portrait_drop_cache(world->portrait);
    example_portrait_free(world->portrait);
    world->portrait = NULL;
}

static void close_card_cb(lv_event_t *event)
{
    (void)event;
    close_card(s_world);
}

static void show_card(WORLD_T *world)
{
    world->card = panel(world->screen, 0, 0, LV_PCT(100), LV_PCT(100), INK);
    lv_obj_set_style_bg_opa(world->card, LV_OPA_40, 0);
    lv_obj_add_flag(world->card, LV_OBJ_FLAG_CLICKABLE);

    /* Coordinates are relative to the supplied 444×284 card at (18, 18). */
    lv_obj_t *card = panel(world->card, 18, 18, 444, 284, CHARACTER_UI_PAPER);
    lv_obj_set_style_bg_opa(card, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_image_src(card, &character_ui_card_panel, 0);
    lv_obj_set_style_text_font(card, &world_card_font, 0);

    world->card_portrait = pixel_image(card);
    lv_obj_set_pos(world->card_portrait, 21, 28);
    world->card_portrait_status = caption(card, "正在加载头像…", WOOD);
    lv_obj_set_pos(world->card_portrait_status, 21, 83);
    lv_obj_set_width(world->card_portrait_status, 2 * CARD_PORTRAIT_EDGE);
    lv_obj_set_style_text_font(world->card_portrait_status, &chat_font, 0);
    lv_obj_set_style_text_align(world->card_portrait_status, LV_TEXT_ALIGN_CENTER, 0);

    world->card_title = caption(card, "角色", CHARACTER_UI_PINE);
    lv_obj_set_pos(world->card_title, 166, 24);
    lv_obj_set_size(world->card_title, 250, 27);
    lv_label_set_long_mode(world->card_title, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(world->card_title, &chat_font, 0);
    lv_obj_set_style_text_letter_space(world->card_title, 1, 0);
    lv_obj_t *details = world->card_body = panel(card, 166, 66, 254, 146, CHARACTER_UI_PAPER);
    lv_obj_set_style_bg_opa(details, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(details, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(details, LV_DIR_VER);
    lv_obj_remove_flag(details, LV_OBJ_FLAG_SCROLL_CHAIN_VER | LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_set_scrollbar_mode(details, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_bg_color(details, lv_color_hex(WOOD), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(details, LV_OPA_40, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(details, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(details, 9, 0);
    lv_obj_set_style_pad_bottom(details, 5, 0);
    lv_obj_set_flex_flow(details, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_text_font(details, &chat_font, 0);
    lv_obj_set_style_pad_row(details, 7, 0);
    world->card_message = caption(details, "正在读取角色资料…", WOOD);
    lv_obj_set_width(world->card_message, LV_PCT(100));

    world->card_chat = button(card, "开始聊天", 18, 220, 270, 48, command_cb, WORLD_COMMAND_CHAT);
    lv_obj_t *back = button(card, "返回", 292, 220, 130, 48, close_card_cb, 0);
    lv_obj_set_style_bg_image_src(world->card_chat, &character_ui_card_start, 0);
    lv_obj_set_style_bg_image_src(back, &character_ui_card_back, 0);
    lv_obj_t *buttons[] = {world->card_chat, back};
    for (unsigned i = 0; i < sizeof(buttons) / sizeof(buttons[0]); ++i) {
        lv_obj_set_style_bg_opa(buttons[i], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(buttons[i], 0, 0);
        lv_obj_set_style_bg_image_opa(buttons[i], LV_OPA_80, LV_STATE_PRESSED);
    }
    set_enabled(world->card_chat, false);
}

static void interact_cb(lv_event_t *event)
{
    (void)event;
    WORLD_T *world = s_world;
    if (world->busy || world->card) return;
    unsigned slot = chat_slot(world, front_cell(world));
    if (slot == 0) return;
    world->card_slot = slot - 1;
    memcpy(world->card_character_id, world->save.character_ids[slot - 1],
           sizeof(world->card_character_id));
    world->busy = world->schedule(WORLD_COMMAND_INTERACT);
    if (world->busy) {
        show_card(world);
    } else {
        show_error("Could not open character card");
    }
}

/* The cached CHARACTER_BG is the original JSON. Cap nesting before parsing it
 * on the small World action task stack. Profile text is optional. */
static bool profile_depth_ok(const char *json)
{
    unsigned depth = 0;
    bool quoted = false;
    for (; *json; ++json) {
        if (quoted && *json == '\\' && json[1]) ++json;
        else if (*json == '"') quoted = !quoted;
        else if (!quoted && (*json == '{' || *json == '[') && ++depth > 12) return false;
        else if (!quoted && (*json == '}' || *json == ']') && depth) --depth;
    }
    return true;
}

static cJSON *load_card_profile(const char *id)
{
    char *params = character_cache_params(id);
    if (!params) return NULL;
    cJSON *context = cJSON_Parse(params);
    Free(params);
    cJSON *value = cJSON_DetachItemFromObjectCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(context, "CHARACTER_BG"), "value");
    cJSON_Delete(context);
    const char *background = cJSON_GetStringValue(value);
    cJSON *profile = background && profile_depth_ok(background) ? cJSON_Parse(background) : NULL;
    cJSON_Delete(value);
    return profile;
}

static void append_profile_text(char *out, size_t cap, const char *value)
{
    if (!value) return;
    value += strspn(value, " \t\r\n");
    if (!*value) return;
    size_t used = strlen(out);
    const char *separator = used ? "、" : "";
    size_t separator_len = strlen(separator);
    const char *ellipsis = "…";
    size_t ellipsis_len = strlen(ellipsis);
    if (cap - used <= separator_len + ellipsis_len) return;
    memcpy(out + used, separator, separator_len);
    used += separator_len;
    size_t len = strlen(value);
    if (len < cap - used) {
        memcpy(out + used, value, len + 1);
    } else {
        len = cap - used - ellipsis_len - 1;
        while (len && ((unsigned char)value[len] & 0xC0) == 0x80) --len;
        memcpy(out + used, value, len);
        memcpy(out + used + len, ellipsis, ellipsis_len + 1);
    }
}

static void profile_text(const cJSON *profile, const char *key, char *out, size_t cap)
{
    out[0] = '\0';
    const cJSON *field = cJSON_GetObjectItemCaseSensitive(profile, key);
    if (cJSON_IsArray(field)) {
        const cJSON *item;
        cJSON_ArrayForEach(item, field) {
            append_profile_text(out, cap, cJSON_GetStringValue(item));
        }
    } else {
        append_profile_text(out, cap, cJSON_GetStringValue(field));
    }
}

static void card_section(lv_obj_t *body, const char *title, const char *text)
{
    if (!text[0]) return;
    lv_obj_t *section = panel(body, 0, 0, LV_PCT(100), LV_SIZE_CONTENT, CHARACTER_UI_PAPER);
    lv_obj_set_flex_flow(section, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(section, 1, 0);
    caption(section, title, CHARACTER_UI_PINE);
    lv_obj_t *value = caption(section, text, CHARACTER_UI_INK);
    lv_obj_set_width(value, LV_PCT(100));
    lv_obj_set_style_text_line_space(value, 4, 0);
}

static void render_card_profile(WORLD_T *world, const cJSON *profile)
{
    char text[1025];
    profile_text(profile, "species", text, 129);
    card_section(world->card_body, "物种", text);
    bool shown = text[0] != '\0';
    profile_text(profile, "personality", text, 385);
    card_section(world->card_body, "性格", text);
    shown = shown || text[0];
    profile_text(profile, "backstory", text, sizeof(text));
    if (!text[0]) profile_text(profile, "background", text, sizeof(text));
    if (!text[0]) profile_text(profile, "description", text, sizeof(text));
    card_section(world->card_body, "故事", text);
    shown = shown || text[0];
    if (shown || !world->card_details.greeting[0]) {
        lv_obj_add_flag(world->card_message, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text(world->card_message, world->card_details.greeting);
        lv_obj_set_style_text_line_space(world->card_message, 4, 0);
    }
}

static EXAMPLE_PORTRAIT_T *load_legacy_portrait(unsigned slot, const char *id)
{
    if (!character_id_valid(id)) return NULL;
    size_t size;
    uint8_t *png = world_portrait_read(slot, id, &size);
    EXAMPLE_PORTRAIT_T *portrait = example_portrait_decode(png, size);
    if (png) {
        tal_kv_free(png);
        if (portrait) return portrait;
    }

    png = receiver_get_portrait(id, WORLD_PORTRAIT_MAX_BYTES, &size, CARD_PORTRAIT_TIMEOUT_MS);
    portrait = example_portrait_decode(png, size);
    if (portrait) {
        OPERATE_RET result = world_portrait_write(slot, id, png, size);
        if (result != OPRT_OK) PR_WARN("Could not save World portrait in slot %u: %d", slot, result);
    }
    if (png) Free(png);
    return portrait;
}

static void load_card_info(WORLD_T *world, bool load_portrait)
{
    WORLD_MATERIALS_T materials;
    OPERATE_RET result = world_materials_open(&materials);
    const char *id = world->card_character_id;
    const WORLD_MATERIAL_T *entry = result == OPRT_OK ? world_materials_find(&materials, id) : NULL;
    char *json = world_materials_profile(entry);
    cJSON *profile = json && profile_depth_ok(json) ? cJSON_ParseWithOpts(json, NULL, true) : NULL;
    lv_free(json);
    EXAMPLE_PORTRAIT_T *portrait = load_portrait && entry ?
                                  example_portrait_decode(entry->portrait, entry->portrait_size) : NULL;
    world_materials_close(&materials);

    bool local = cJSON_IsObject(profile);
    bool ready = local;
    if (ready) {
        profile_text(profile, "name", world->card_details.name, sizeof(world->card_details.name));
        profile_text(profile, "first_greeting", world->card_details.greeting, sizeof(world->card_details.greeting));
        if (!world->card_details.name[0]) strcpy(world->card_details.name, id);
    } else {
        cJSON_Delete(profile);
        ready = character_cache_card(id, &world->card_details) == 0;
        profile = ready ? load_card_profile(id) : NULL;
    }
    if (load_portrait && !portrait) portrait = load_legacy_portrait(world->card_slot, id);
    lv_vendor_disp_lock();
    world->busy = false;
    if (world->card) {
        world->card_profile_local = local;
        world->card_profile_pending = !ready;
        if (load_portrait) {
            if (portrait && example_portrait_show(world->card_portrait, portrait, world->anim_frame)) {
                world->portrait = portrait;
                portrait = NULL;
                lv_obj_add_flag(world->card_portrait_status, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_label_set_text(world->card_portrait_status, "头像暂不可用");
            }
        }
        if (ready) {
            lv_label_set_text(world->card_title, world->card_details.name);
            render_card_profile(world, profile);
        } else if (load_portrait) {
            strcpy(world->card_details.name, world->card_character_id);
            world->card_details.greeting[0] = '\0';
            lv_label_set_text(world->card_message, "角色资料正在同步。");
        }
        if (load_portrait) set_enabled(world->card_chat, true);
    }
    lv_vendor_disp_unlock();
    example_portrait_free(portrait);
    cJSON_Delete(profile);
}

static void open_card_chat(WORLD_T *world)
{
    if (!world->card_profile_local) {
        (void)character_cache_card(world->card_character_id, &world->card_details);
    }
    lv_vendor_disp_lock();
    world->busy = false;
    if (world->card &&
        example_chat_open(world->screen, world->card_character_id, world->card_details.name,
                          world->card_details.greeting, world->portrait, world->anim_frame)) {
        world->portrait = NULL;
        close_card(world);
    }
    lv_vendor_disp_unlock();
}

static void draw_placement(WORLD_T *world, unsigned cell)
{
    if (world->placed[cell] != NULL) {
        lv_obj_delete(world->placed[cell]);
        world->placed[cell] = NULL;
    }
    if (world->save.cells[cell] != 0) {
        unsigned slot = world->save.cells[cell] - 1;
        unsigned frame = world->save.sprites[slot].animated ? world->anim_frame : 0;
        lv_obj_t *obj = pixel_image(world->map);
        lv_image_set_src(obj, &world->assets[slot][frame]);
        move_to_cell(obj, cell);
        world->placed[cell] = obj;
        if (world->cursor != NULL) {
            lv_obj_move_to_index(world->cursor, -1);
        }
    }
}

static void animate_placements(lv_timer_t *timer)
{
    WORLD_T *world = lv_timer_get_user_data(timer);
    /* The worker stages cell edits and writes Flash while World is busy. */
    if (world->busy) return;
    if (world->card && world->card_profile_pending &&
        character_cache_card(world->card_character_id, NULL) == 0) {
        world->busy = world->schedule(WORLD_COMMAND_CARD_PROFILE);
    }

    world->anim_frame ^= 1U;
    example_chat_set_frame(world->anim_frame);
    if (example_portrait_animated(world->portrait)) {
        example_portrait_show(world->card_portrait, world->portrait, world->anim_frame);
    }
    for (unsigned cell = 0; cell < WORLD_CELL_COUNT; ++cell) {
        if (world->placed[cell] == NULL) continue;
        unsigned slot = world->save.cells[cell] - 1;
        if (world->save.sprites[slot].animated) {
            lv_image_set_src(world->placed[cell], &world->assets[slot][world->anim_frame]);
        }
    }
}

static bool load_static_png(const lv_draw_buf_t *image, WORLD_SPRITE_FRAME_T *frame)
{
    unsigned left = image->header.w, right = 0;
    unsigned top = image->header.h, bottom = 0;
    unsigned stride = image->header.stride;
    for (unsigned y = 0; y < image->header.h; ++y) {
        for (unsigned x = 0; x < image->header.w; ++x) {
            if (image->data[y * stride + x * 4 + 3] != 0) {
                if (x < left) left = x;
                if (x >= right) right = x + 1;
                if (y < top) top = y;
                if (y >= bottom) bottom = y + 1;
            }
        }
    }
    if (right <= left || bottom <= top) {
        return false;
    }

    unsigned w = right - left;
    unsigned h = bottom - top;
    unsigned edge = w > h ? w : h;
    /* Fit into a tile, keeping one pixel of breathing room and the feet aligned. */
    unsigned out_w = (w * SPRITE_CONTENT_EDGE + edge - 1) / edge;
    unsigned out_h = (h * SPRITE_CONTENT_EDGE + edge - 1) / edge;
    unsigned x0 = (WORLD_SPRITE_EDGE - out_w) / 2;
    unsigned y0 = WORLD_SPRITE_EDGE - out_h - 1;
    for (unsigned y = 0; y < out_h; ++y) {
        unsigned sy0 = top + y * h / out_h;
        unsigned sy1 = top + ((y + 1) * h + out_h - 1) / out_h;
        for (unsigned x = 0; x < out_w; ++x) {
            unsigned sx0 = left + x * w / out_w;
            unsigned sx1 = left + ((x + 1) * w + out_w - 1) / out_w;
            uint32_t alpha = 0;
            uint32_t colors[3] = {0};
            for (unsigned sy = sy0; sy < sy1; ++sy) {
                for (unsigned sx = sx0; sx < sx1; ++sx) {
                    const uint8_t *in = image->data + sy * stride + sx * 4;
                    alpha += in[3];
                    for (unsigned c = 0; c < 3; ++c) {
                        colors[c] += in[c] * in[3];
                    }
                }
            }
            if (alpha != 0) {
                unsigned samples = (sy1 - sy0) * (sx1 - sx0);
                uint8_t *out = &frame->pixels[((y + y0) * WORLD_SPRITE_EDGE + x0 + x) * 4];
                for (unsigned c = 0; c < 3; ++c) {
                    out[c] = colors[c] / alpha;
                }
                out[3] = (alpha + samples - 1) / samples;
            }
        }
    }
    return true;
}

static bool copy_png_frame(const lv_draw_buf_t *image, WORLD_SPRITE_FRAME_T *frame, unsigned index)
{
    const unsigned row_bytes = WORLD_SPRITE_EDGE * 4;
    unsigned y0 = WORLD_SPRITE_EDGE - image->header.h;
    bool visible = false;
    for (unsigned y = 0; y < image->header.h; ++y) {
        const uint8_t *row = image->data + y * image->header.stride + index * row_bytes;
        memcpy(frame->pixels + (y0 + y) * row_bytes, row, row_bytes);
        for (unsigned x = 0; !visible && x < WORLD_SPRITE_EDGE; ++x) {
            visible = row[x * 4 + 3] != 0;
        }
    }
    return visible;
}

static bool load_png_sprite(const lv_draw_buf_t *image, WORLD_SPRITE_T *sprite)
{
    if (image->header.w == 2 * WORLD_SPRITE_EDGE && image->header.h <= WORLD_SPRITE_EDGE) {
        /* The Mac has already scaled and aligned both halves. Keep those pixels and colors. */
        if (copy_png_frame(image, &sprite->frames[0], 0) && copy_png_frame(image, &sprite->frames[1], 1)) {
            sprite->animated = memcmp(&sprite->frames[0], &sprite->frames[1],
                                      sizeof(WORLD_SPRITE_FRAME_T)) != 0;
            return true;
        }
        /* A sheet-shaped image with an empty half can still be used as a static PNG. */
        memset(&sprite->frames[0], 0, sizeof(sprite->frames[0]));
    }
    return load_static_png(image, &sprite->frames[0]);
}

static unsigned page_count(const WORLD_TRAY_T *tray)
{
    return (tray->count + MATERIALS_PER_PAGE - 1) / MATERIALS_PER_PAGE;
}

static OPERATE_RET list_materials(WORLD_TRAY_T *tray, const WORLD_MATERIALS_T *materials,
                                 const WORLD_SAVE_T *save, const char *excluded_id)
{
    tray->recent_count = materials->count;
    for (unsigned i = 0; i < materials->count; ++i) {
        EXAMPLE_ALBUM_PHOTO_T *entry = &tray->entries[i];
        snprintf(entry->name, sizeof(entry->name), "c_%s.png", materials->entries[i].id);
        entry->format = ALBUM_IMAGE_FORMAT_PNG;
    }
    uint32_t album_count = 0;
    OPERATE_RET result = example_album_list(tray->entries + tray->recent_count,
                                           EXAMPLE_ALBUM_MAX_PHOTOS, &album_count);
    if (result != OPRT_OK) return result;

    uint32_t used = world_save_used_slots(save);
    for (unsigned i = 0; i < tray->recent_count; ++i) {
        const char *id = materials->entries[i].id;
        if ((!excluded_id || strcmp(id, excluded_id) != 0) && !world_save_has_character(save, used, id)) {
            tray->available[tray->count++] = i;
        }
    }
    for (unsigned slot = 0; slot < WORLD_ASSET_COUNT; ++slot) {
        const char *id = save->character_ids[slot];
        if ((save->returned_slots & (1U << slot)) &&
            (!excluded_id || strcmp(id, excluded_id) != 0) &&
            !world_materials_find(materials, id) && !world_save_has_character(save, used, id)) {
            tray->available[tray->count++] = MATERIAL_ENTRIES + slot;
        }
    }
    for (unsigned i = tray->recent_count; i < tray->recent_count + album_count; ++i) {
        const EXAMPLE_ALBUM_PHOTO_T *entry = &tray->entries[i];
        if (entry->format != ALBUM_IMAGE_FORMAT_PNG) continue;
        char id[CHARACTER_ID_LEN + 1];
        material_character_id(entry->name, id);
        if ((excluded_id && strcmp(id, excluded_id) == 0) || world_materials_find(materials, id) ||
            world_save_has_character(save, save->returned_slots, id)) continue;
        if (!world_save_has_character(save, used, id)) tray->available[tray->count++] = i;
    }
    return OPRT_OK;
}

static OPERATE_RET load_page(WORLD_TRAY_T *tray, const WORLD_MATERIALS_T *materials,
                             const WORLD_SAVE_T *save, unsigned page)
{
    unsigned pages = page_count(tray);
    tray->page = page < pages ? page : pages ? pages - 1 : 0;
    for (unsigned i = 0; i < MATERIALS_PER_PAGE; ++i) {
        unsigned index = tray->page * MATERIALS_PER_PAGE + i;
        if (index >= tray->count) break;
        unsigned entry_index = tray->available[index];
        if (entry_index >= MATERIAL_ENTRIES) {
            tray->sprites[i] = save->sprites[entry_index - MATERIAL_ENTRIES];
            tray->ready[i] = true;
            continue;
        }
        bool recent = entry_index < tray->recent_count;
        lv_draw_buf_t *image = NULL;
        if (recent) {
            const WORLD_MATERIAL_T *entry = &materials->entries[entry_index];
            image = example_image_decode_png(entry->sprite, entry->sprite_size);
        } else {
            uint8_t *data = NULL;
            size_t size = 0;
            OPERATE_RET result = example_album_read(tray->entries[entry_index].name, &data, &size);
            if (result != OPRT_OK) return result;
            image = example_image_decode_png(data, size);
            example_album_release_data(data);
        }
        if (image != NULL) {
            tray->ready[i] = load_png_sprite(image, &tray->sprites[i]);
            lv_draw_buf_destroy(image);
        }
        if (recent && !tray->ready[i]) return OPRT_COM_ERROR;
    }
    return OPRT_OK;
}

static OPERATE_RET load_tray(WORLD_T *world, WORLD_TRAY_T *tray, unsigned page, uint8_t recalled,
                             const char *excluded_id)
{
    memset(tray, 0, sizeof(*tray));
    WORLD_MATERIALS_T materials;
    OPERATE_RET result = world_materials_open(&materials);
    if (result == OPRT_OK || result == OPRT_NOT_FOUND) {
        /* The photo album is volatile. Keep the map sprite when the archive cannot supply it. */
        if (recalled && !world_materials_find(&materials, world->save.character_ids[recalled - 1])) {
            world->save.returned_slots |= 1U << (recalled - 1);
        }
        result = list_materials(tray, &materials, &world->save, excluded_id);
        if (result == OPRT_OK) result = load_page(tray, &materials, &world->save, page);
        if (result != OPRT_OK) PR_WARN("World material tray load failed: %d", result);
    }
    world_materials_close(&materials);
    return result;
}

static void draw_page(WORLD_T *world)
{
    for (unsigned i = 0; i < MATERIALS_PER_PAGE; ++i) {
        lv_image_cache_drop(&world->thumb_images[i]);
        set_enabled(world->slots[i], world->tray.ready[i]);
        if (world->tray.ready[i]) {
            lv_obj_remove_flag(world->thumbs[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(world->thumbs[i], LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_invalidate(world->slots[i]);
    }
    unsigned pages = page_count(&world->tray);
    set_enabled(world->prev, world->tray.page > 0);
    set_enabled(world->next, world->tray.page + 1 < pages);
    if (pages == 0) {
        lv_label_set_text(world->page_number, "");
        lv_obj_remove_flag(world->empty, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text_fmt(world->page_number, "%u/%u", world->tray.page + 1, pages);
        lv_obj_add_flag(world->empty, LV_OBJ_FLAG_HIDDEN);
    }
    show_selection(world);
}

static void build_tray(WORLD_T *world)
{
    const int margin = 6, padding = 4, gap = 3;
    const int arrow_width = 30, number_width = 28, refresh_width = 32;
    const int tray_width = LV_HOR_RES - 2 * margin;
    const int fixed_width = 2 * arrow_width + number_width + refresh_width +
                            (MATERIALS_PER_PAGE + 3) * gap;
    const int slot_width = (tray_width - 2 * padding - fixed_width) / MATERIALS_PER_PAGE;
    int x = (tray_width - fixed_width - MATERIALS_PER_PAGE * slot_width) / 2;
    lv_obj_t *tray = panel(world->screen, margin, LV_VER_RES - 54, tray_width, 48, FRAME);
    lv_obj_set_style_bg_opa(tray, LV_OPA_90, 0);
    lv_obj_set_style_radius(tray, 6, 0);
    world->prev = overlay_button(tray, LV_SYMBOL_LEFT, x, padding, arrow_width, 40,
                                  command_cb, WORLD_COMMAND_PREV);
    x += arrow_width + gap;
    for (unsigned i = 0; i < MATERIALS_PER_PAGE; ++i) {
        world->slots[i] = button(tray, NULL, x, padding, slot_width, 40, select_cb, i);
        world->thumbs[i] = pixel_image(world->slots[i]);
        lv_image_set_src(world->thumbs[i], &world->thumb_images[i]);
        lv_obj_center(world->thumbs[i]);
        x += slot_width + gap;
    }
    world->empty = caption(tray, "No character materials", LINEN);
    lv_obj_center(world->empty);
    world->next = overlay_button(tray, LV_SYMBOL_RIGHT, x, padding, arrow_width, 40,
                                  command_cb, WORLD_COMMAND_NEXT);
    x += arrow_width + gap;
    world->page_number = caption(tray, "", LINEN);
    lv_obj_set_width(world->page_number, number_width);
    lv_obj_set_style_text_align(world->page_number, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(world->page_number, LV_ALIGN_LEFT_MID, x, 0);
    x += number_width + gap;
    overlay_button(tray, LV_SYMBOL_REFRESH, x, padding, refresh_width, 40, command_cb, WORLD_COMMAND_REFRESH);
}

static void build_screen(WORLD_T *world)
{
    lv_obj_t *screen = lv_obj_create(NULL);
    world->screen = screen;
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x91AA60), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_image_src(screen, &world->grass_background, 0);
    lv_obj_set_style_bg_image_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_image_tiled(screen, true, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    world->map = panel(screen, (LV_HOR_RES - WORLD_COLS * WORLD_TILE_EDGE) / 2,
                       (LV_VER_RES - WORLD_ROWS * WORLD_TILE_EDGE) / 2,
                       WORLD_COLS * WORLD_TILE_EDGE, WORLD_ROWS * WORLD_TILE_EDGE, 0x91AA60);
    lv_obj_set_style_bg_image_src(world->map, &world->grass_background, 0);
    lv_obj_set_style_bg_image_opa(world->map, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_image_tiled(world->map, true, 0);
    lv_obj_t *farm_image = lv_image_create(world->map);
    lv_image_set_src(farm_image, &world->background);
    lv_obj_set_pos(farm_image, WORLD_ART_OFFSET_COL * WORLD_TILE_EDGE, 0);
    for (unsigned i = 0; i < WORLD_CELL_COUNT; ++i) {
        draw_placement(world, i);
    }
    world->player_image = lv_image_create(world->map);
    world->cursor = panel(world->map, 0, 0, WORLD_TILE_EDGE, WORLD_TILE_EDGE, LINEN);
    lv_obj_set_style_bg_opa(world->cursor, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(world->cursor, 2, 0);
    lv_obj_set_style_radius(world->cursor, 2, 0);
    lv_obj_set_style_outline_width(world->cursor, 1, 0);
    lv_obj_set_style_outline_color(world->cursor, lv_color_hex(HUD_BG), 0);

    overlay_button(screen, LV_SYMBOL_LEFT, 6, 6, 42, 38, command_cb, WORLD_COMMAND_CLOSE);
    world->delete_material = overlay_button(screen, "Delete", LV_HOR_RES - 68, 6, 62, 38,
                                            command_cb, WORLD_COMMAND_DELETE);

    overlay_button(screen, LV_SYMBOL_UP, 52, 122, 44, 44, move_cb, WORLD_UP);
    overlay_button(screen, LV_SYMBOL_LEFT, 6, 168, 44, 44, move_cb, WORLD_LEFT);
    overlay_button(screen, LV_SYMBOL_DOWN, 52, 168, 44, 44, move_cb, WORLD_DOWN);
    overlay_button(screen, LV_SYMBOL_RIGHT, 98, 168, 44, 44, move_cb, WORLD_RIGHT);

    const int action_width = 62, action_step = action_width + 6;
    const int action_x = LV_HOR_RES - 6 - action_width - 2 * action_step;
    const int action_y = LV_VER_RES - 100;
    world->put = overlay_button(screen, "Put", action_x, action_y, action_width, 40,
                                command_cb, WORLD_COMMAND_PUT);
    world->chat = overlay_button(screen, "Chat", action_x + action_step, action_y, action_width, 40,
                                 interact_cb, 0);
    world->recall = overlay_button(screen, "Recall", action_x + 2 * action_step, action_y, action_width, 40,
                                   command_cb, WORLD_COMMAND_RECALL);
    lv_obj_set_style_bg_color(world->chat, lv_color_hex(0x28574B), 0);
    lv_obj_set_style_bg_color(world->chat, lv_color_hex(0x3E7668), LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(world->chat, lv_color_hex(HUD_BG), LV_STATE_DISABLED);
    lv_obj_set_style_border_color(world->chat, lv_color_hex(CHAT_HIGHLIGHT), 0);
    lv_obj_set_style_border_opa(world->chat, LV_OPA_COVER, 0);
    lv_obj_set_style_border_opa(world->chat, LV_OPA_50, LV_STATE_DISABLED);

    build_tray(world);
    draw_page(world);
    change_view(world);
    lv_screen_load(screen);
}

void example_world_open(lv_obj_t *home, bool storage_ready, WORLD_SCHEDULE_CB schedule)
{
    lv_vendor_disp_lock();
    bool can_open = s_world == NULL && lv_screen_active() == home;
    lv_vendor_disp_unlock();
    if (!can_open) {
        return;
    }

    WORLD_T *world = Malloc(sizeof(*world));
    uint16_t *farm = Malloc(WORLD_FARM_WIDTH * WORLD_FARM_HEIGHT * sizeof(*farm));
    if (world == NULL || farm == NULL) {
        if (world != NULL) Free(world);
        if (farm != NULL) Free(farm);
        PR_ERR("World allocation failed");
        return;
    }
    memset(world, 0, sizeof(*world));
    world->home = home;
    world->storage_ready = storage_ready;
    world->farm_pixels = farm;
    world->schedule = schedule;
    world->facing = WORLD_DOWN;
    world->position = WORLD_SPAWN_CELL;

    const char *error = NULL;
    if (!storage_ready) {
        error = "Storage unavailable";
    } else if (world_save_load(&world->save) != OPRT_OK) {
        error = "Could not read save";
        world->storage_ready = false;
    }
    if (world->storage_ready) character_cache_update_world(&world->save);
    if (storage_ready) tal_kv_log_world_usage();
    if (load_tray(world, &world->tray, 0, 0, NULL) != OPRT_OK) {
        memset(&world->tray, 0, sizeof(world->tray));
        if (!error) error = "Could not load materials";
    }
    world_art_load(farm, world->player_pixels);
    /* Repeat an unobstructed grass tile around the existing playable map. */
    for (unsigned y = 0; y < WORLD_TILE_EDGE; ++y) {
        memcpy(&world->grass_pixels[y * WORLD_TILE_EDGE],
               &farm[y * WORLD_FARM_WIDTH],
               WORLD_TILE_EDGE * sizeof(*farm));
    }
    world->background = image_source(farm, WORLD_FARM_WIDTH, WORLD_FARM_HEIGHT, LV_COLOR_FORMAT_RGB565);
    world->grass_background = image_source(world->grass_pixels, WORLD_TILE_EDGE, WORLD_TILE_EDGE,
                                           LV_COLOR_FORMAT_RGB565);
    for (unsigned i = 0; i < WORLD_DIRECTION_COUNT; ++i) {
        world->player[i] = image_source(world->player_pixels[i].pixels, WORLD_TILE_EDGE,
                                        WORLD_TILE_EDGE, LV_COLOR_FORMAT_ARGB8888);
    }
    for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
        for (unsigned frame = 0; frame < WORLD_SPRITE_FRAME_COUNT; ++frame) {
            world->assets[i][frame] = image_source(world->save.sprites[i].frames[frame].pixels,
                                                   WORLD_SPRITE_EDGE, WORLD_SPRITE_EDGE,
                                                   LV_COLOR_FORMAT_ARGB8888);
        }
    }
    for (unsigned i = 0; i < MATERIALS_PER_PAGE; ++i) {
        world->thumb_images[i] = image_source(world->tray.sprites[i].frames[0].pixels, WORLD_SPRITE_EDGE,
                                              WORLD_SPRITE_EDGE, LV_COLOR_FORMAT_ARGB8888);
    }

    lv_vendor_disp_lock();
    s_world = world;
    world->original_rotation = lv_display_get_rotation(NULL);
    if (LV_HOR_RES < LV_VER_RES) {
        lv_display_set_rotation(NULL, (world->original_rotation + 1) % 4);
    }
    build_screen(world);
    if (world->storage_ready) world_sync_pose(world->position, world->facing);
    world->anim_timer = lv_timer_create(animate_placements, ANIM_PERIOD_MS, world);
    if (world->anim_timer == NULL) PR_WARN("World animation timer allocation failed");
    if (error) show_error(error);
    lv_vendor_disp_unlock();
}

static void close_world(WORLD_T *world)
{
    lv_vendor_disp_lock();
    if (world->anim_timer != NULL) lv_timer_delete(world->anim_timer);
    example_chat_close();
    if (world->card) close_card(world);
    lv_display_set_rotation(NULL, world->original_rotation);
    lv_screen_load(world->home);
    lv_obj_delete(world->screen);
    lv_image_cache_drop(&world->background);
    lv_image_cache_drop(&world->grass_background);
    for (unsigned i = 0; i < WORLD_DIRECTION_COUNT; ++i) {
        lv_image_cache_drop(&world->player[i]);
    }
    for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
        for (unsigned frame = 0; frame < WORLD_SPRITE_FRAME_COUNT; ++frame) {
            lv_image_cache_drop(&world->assets[i][frame]);
        }
    }
    for (unsigned i = 0; i < MATERIALS_PER_PAGE; ++i) {
        lv_image_cache_drop(&world->thumb_images[i]);
    }
    s_world = NULL;
    lv_vendor_disp_unlock();
    Free(world->farm_pixels);
    Free(world);
}

static void change_page(WORLD_T *world, WORLD_COMMAND_E command)
{
    unsigned page = world->tray.page;
    if (command == WORLD_COMMAND_REFRESH) {
        page = 0;
    } else if (command == WORLD_COMMAND_PREV && page > 0) {
        --page;
    } else if (command == WORLD_COMMAND_NEXT && page + 1 < page_count(&world->tray)) {
        ++page;
    }
    WORLD_TRAY_T *tray = Malloc(sizeof(*tray));
    bool loaded = tray != NULL && load_tray(world, tray, page, 0, NULL) == OPRT_OK;
    lv_vendor_disp_lock();
    if (loaded) {
        if (world->tray.page != tray->page || command == WORLD_COMMAND_REFRESH) {
            world->selection[0] = '\0';
        }
        world->tray = *tray;
        draw_page(world);
        change_view(world);
    } else {
        show_error("Could not load materials");
    }
    world->busy = false;
    lv_vendor_disp_unlock();
    if (tray != NULL) Free(tray);
}

static void edit_cell(WORLD_T *world, WORLD_COMMAND_E command)
{
    unsigned target = front_cell(world);
    bool selected_recent = world->selected_recent;
    bool can_edit = world->storage_ready && target < WORLD_CELL_COUNT;
    bool changed = false;
    WORLD_TRAY_T *tray = NULL;
    const char *error = NULL;
    if (can_edit) {
        uint8_t previous = world->save.cells[target];
        uint16_t returned = world->save.returned_slots;
        if (command == WORLD_COMMAND_RECALL && previous != 0) {
            world->save.cells[target] = 0;
        } else if (command == WORLD_COMMAND_PUT && world->selection[0] != '\0') {
            WORLD_PUT_RESULT_E result = world_save_put(&world->save, target, &world->selected_sprite,
                                                       world->selected_character_id);
            if (result == WORLD_PUT_ALREADY_PLACED) error = "Character already placed";
            if (result == WORLD_PUT_FULL) error = "16 different materials max";
        }
        if (world->save.cells[target] != previous) {
            unsigned slot = (previous ? previous : world->save.cells[target]) - 1;
            bool refresh = world->save.character_ids[slot][0] != '\0';
            if (refresh) tray = Malloc(sizeof(*tray));
            if (refresh && (tray == NULL || load_tray(world, tray, world->tray.page, previous, NULL) != OPRT_OK)) {
                error = "Could not load materials";
            } else {
                OPERATE_RET rt = world_sync_save(&world->save);
                if (rt == OPRT_OK) {
                    character_cache_update_world(&world->save);
                    changed = true;
                } else {
                    error = "Save failed";
                    PR_ERR("World save failed: %d", rt);
                }
            }
            if (!changed) {
                world->save.cells[target] = previous;
                world->save.returned_slots = returned;
            }
        }
    }

    lv_vendor_disp_lock();
    if (changed) {
        unsigned id = world->save.cells[target];
        if (id != 0) {
            for (unsigned frame = 0; frame < WORLD_SPRITE_FRAME_COUNT; ++frame) {
                lv_image_cache_drop(&world->assets[id - 1][frame]);
            }
        }
        draw_placement(world, target);
        if (tray != NULL) {
            world->tray = *tray;
            draw_page(world);
        }
    }
    change_view(world);
    if (error) show_error(error);
    world->busy = false;
    lv_vendor_disp_unlock();
    if (tray != NULL) Free(tray);

    if (changed && command == WORLD_COMMAND_PUT && !selected_recent) {
        unsigned slot = world->save.cells[target] - 1;
        example_portrait_free(load_legacy_portrait(slot, world->save.character_ids[slot]));
    }
}

static void delete_material(WORLD_T *world)
{
    const char *id = world->selected_character_id;
    if (!world->storage_ready || !character_id_valid(id) ||
        world_save_has_character(&world->save, world_save_used_slots(&world->save), id)) {
        lv_vendor_disp_lock();
        world->busy = false;
        lv_vendor_disp_unlock();
        return;
    }

    WORLD_TRAY_T *tray = Malloc(sizeof(*tray));
    OPERATE_RET result = tray ? load_tray(world, tray, world->tray.page, 0, id) : OPRT_MALLOC_FAILED;
    if (result == OPRT_OK) {
        result = world_materials_remove(id);
        if (result == OPRT_NOT_FOUND) result = OPRT_OK;
    }
    if (result == OPRT_OK) {
        uint16_t returned = world->save.returned_slots;
        for (unsigned slot = 0; slot < WORLD_ASSET_COUNT; ++slot) {
            if ((returned & (1U << slot)) && strcmp(world->save.character_ids[slot], id) == 0) {
                world->save.returned_slots &= ~(1U << slot);
            }
        }
        if (world->save.returned_slots != returned) {
            result = world_sync_save(&world->save);
            if (result != OPRT_OK) world->save.returned_slots = returned;
        }
    }

    if (result != OPRT_OK) tal_kv_log_world_usage();
    lv_vendor_disp_lock();
    if (result == OPRT_OK) {
        char filename[ALBUM_FILENAME_MAX_LEN + 1];
        snprintf(filename, sizeof(filename), "c_%s.png", id);
        result = example_album_delete(filename);
        if (result == OPRT_NOT_FOUND) result = OPRT_OK;
    }
    if (result == OPRT_OK) {
        world->selection[0] = '\0';
        world->tray = *tray;
        draw_page(world);
        change_view(world);
    } else {
        PR_WARN("Could not delete World material %s: %d", id, result);
        show_error("Could not delete material");
    }
    world->busy = false;
    lv_vendor_disp_unlock();
    if (tray != NULL) Free(tray);
}

void example_world_dispatch(WORLD_COMMAND_E command)
{
    /* Synchronize with the touch callback before reading its selection or direction. */
    lv_vendor_disp_lock();
    WORLD_T *world = s_world;
    lv_vendor_disp_unlock();
    if (world == NULL) {
        return;
    }

    switch (command) {
    case WORLD_COMMAND_CLOSE:
        close_world(world);
        break;
    case WORLD_COMMAND_PREV:
    case WORLD_COMMAND_NEXT:
    case WORLD_COMMAND_REFRESH:
        change_page(world, command);
        break;
    case WORLD_COMMAND_PUT:
    case WORLD_COMMAND_RECALL:
        edit_cell(world, command);
        break;
    case WORLD_COMMAND_DELETE:
        delete_material(world);
        break;
    case WORLD_COMMAND_INTERACT:
        load_card_info(world, true);
        break;
    case WORLD_COMMAND_CARD_PROFILE:
        load_card_info(world, false);
        break;
    case WORLD_COMMAND_CHAT:
        open_card_chat(world);
        break;
    }
}
