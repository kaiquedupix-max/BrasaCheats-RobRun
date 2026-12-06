/* study2_mundo.inc — fresh WorldEntitiesModel scanner.
   Included by snapshot_writer.c. No code from study2_world_items.inc is reused.
   Handles both WorldEntitiesSetModel wrapper and bare Dictionary`2 (post-4073). */

static Study2WorldLayerStats writer_study2_world_metrics[10];

static const struct {
    ULONG world_off; /* world_model + this -> wrapper or dict field */
    ULONG pos_off;   /* entity + this -> position model ptr */
    ULONG xyz_off;   /* position model + this -> Vec3 xyz */
    UCHAR kind;      /* LootMarkerState.kind value */
    const char *label;
} mundo_kinds[10] = {
    { 0x020, 0x028, 0x010, 32, "Container"    },
    { 0x028, 0x028, 0x010, 33, "Access"       },
    { 0x038, 0x020, 0x010, 34, "Loot"         },
    { 0x040, 0x028, 0x010, 35, "Vehicle loot" },
    { 0x048, 0x038, 0x010, 36, "Door"         },
    { 0x058, 0x028, 0x038, 37, "Vehicle"      },
    { 0x060, 0x0C0, 0x038, 38, "Car"          },
    { 0x068, 0x070, 0x038, 39, "Helicopter"   },
    { 0x0C8, 0x038, 0x010, 40, "Cargo"        },
    { 0x1A0, 0x030, 0x018, 41, "Grenade"      },
};

/* Resolve the Dictionary entries array and count from a pointer stored at field_ptr.
   Accepts both WorldEntitiesSetModel wrapper (inner dict at +0x10) and bare Dictionary`2. */
static int mundo_dict(ULONGLONG field_ptr,
    ULONGLONG *entries_out, ULONG *count_out)
{
    ULONGLONG obj = 0, klass = 0, dict = 0, entries = 0;
    ULONG count = 0, cap = 0;
    char buf[96] = "";
    if(!read_u64(field_ptr, &obj) || !canonical(obj)) return 0;
    if(!read_u64(obj, &klass) || !canonical(klass)) return 0;
    if(!class_name(klass, buf, sizeof(buf))) return 0;
    if(strcmp(buf, "WorldEntitiesSetModel") == 0) {
        if(!read_u64(obj + 0x10, &dict) || !canonical(dict)) return 0;
    } else if(strstr(buf, "Dictionary") != NULL) {
        dict = obj;
    } else {
        return 0;
    }
    if(!read_u64(dict + 0x18, &entries) || !canonical(entries)) return 0;
    if(!read_exact(dict + 0x20, &count, sizeof(count))) return 0;
    if(!read_exact(entries + 0x18, &cap, sizeof(cap))) return 0;
    if(!count || count > 4096 || cap > 4096 || count > cap) return 0;
    *entries_out = entries;
    *count_out = count;
    return 1;
}

/* Insert or update marker in writer_loot_markers[]. */
static void mundo_upsert(ULONGLONG entity, UCHAR kind,
    const char *label, Vec3 pos)
{
    ULONG slot = writer_loot_marker_count;
    for(ULONG i = 0; i < writer_loot_marker_count; i++) {
        if(writer_loot_markers[i].addr == entity &&
           writer_loot_markers[i].kind == kind) { slot = i; break; }
    }
    if(slot == writer_loot_marker_count) {
        if(writer_loot_marker_count >= ESP_LOOT_MARKER_CAPACITY) return;
        writer_loot_marker_count++;
        ZeroMemory(&writer_loot_markers[slot], sizeof(writer_loot_markers[slot]));
    }
    LootMarkerState *m = &writer_loot_markers[slot];
    m->addr  = entity;
    m->pos   = pos;
    m->dist  = 0.0f;
    m->kind  = kind;
    m->rarity = 255;
    m->price = -1;
    m->price_valid = 0;
    m->is_key = 0;
    strncpy_s(m->name, sizeof(m->name), label, _TRUNCATE);
}

/* Scan one world entity kind, populate markers. */
static void mundo_scan_kind(ULONGLONG world, int ki)
{
    ULONGLONG entries = 0;
    ULONG count = 0;
    if(!mundo_dict(world + mundo_kinds[ki].world_off, &entries, &count)) {
        static ULONG fail_log[10];
        if(!(fail_log[ki]++%10)) {
            ULONGLONG obj=0, kl=0; char buf[96]="?";
            read_u64(world+mundo_kinds[ki].world_off,&obj);
            if(canonical(obj)&&read_u64(obj,&kl)&&canonical(kl))
                class_name(kl,buf,sizeof(buf));
            log_line("[MUNDO:FAIL] ki=%d off=0x%X obj=0x%llX cls=%s",
                ki,mundo_kinds[ki].world_off,obj,buf);
        }
        return;
    }
    ULONG accepted = 0;
    for(ULONG i = 0; i < count; i++) {
        ULONGLONG entry = entries + 0x20ULL + (ULONGLONG)i * 0x18ULL;
        LONG hash = -1;
        ULONGLONG entity = 0, pos_model = 0;
        Vec3 pos = {0};
        if(!read_exact(entry, &hash, sizeof(hash)) || hash < 0) continue;
        if(!read_u64(entry + 0x10, &entity) || !canonical(entity)) continue;
        if(!read_u64(entity + mundo_kinds[ki].pos_off, &pos_model) ||
           !canonical(pos_model)) continue;
        if(!read_vec3(pos_model + mundo_kinds[ki].xyz_off, &pos)) continue;
        if(!valid_position(pos)) continue;
        mundo_upsert(entity, mundo_kinds[ki].kind, mundo_kinds[ki].label, pos);
        accepted++;
    }
    writer_study2_world_metrics[ki].entry_count = count;
    writer_study2_world_metrics[ki].positioned_markers = accepted;
    writer_study2_world_metrics[ki].scan_cursor = count;
}

/* Called from snapshot_writer.c main loot scan thread (~150ms cycle). */
static void writer_refresh_study2_world_markers(void)
{
    ULONGLONG world=0, world_class=0;
    static ULONG world_off=0;
    if(!canonical(entities_model)||!canonical(battle_entities_class)) goto clear;
    if(!world_off&&!field_offset_by_name(battle_entities_class,
        "_worldEntitiesModel",&world_off,NULL,0)) goto clear;
    if(!read_u64(entities_model+world_off,&world)||!canonical(world)||
        !read_u64(world,&world_class)||!canonical(world_class)) goto clear;
    writer_loot_marker_count=0;
    ZeroMemory(writer_loot_markers,sizeof(writer_loot_markers));
    ZeroMemory(writer_study2_world_metrics,sizeof(writer_study2_world_metrics));
    for(int k=0;k<10;k++) mundo_scan_kind(world,k);
    return;
clear:
    writer_loot_marker_count=0;
}
