/* Study2 WorldEntitiesModel -> WorldEntitiesSetModel -> typed marker reader.
   Included by snapshot_writer.c so it can use the Stage20 read-only transport. */

#define STUDY2_WORLD_KIND_COUNT 10
#define STUDY2_PUBLIC_LOOT_KIND_COUNT 12
#define STUDY2_WORLD_BATCH_PER_KIND 16
#define STUDY2_WORLD_MAX_ENTRIES 0x10000u
#define STUDY2_WORLD_MAX_MARKERS_PER_KIND 96u

typedef struct Study2WorldKind {
    UCHAR table_index;
    UCHAR marker_kind;
    USHORT reserved;
    ULONG world_field_offset;
    ULONG identity_offset;
    ULONG position_model_offset;
    ULONG position_value_offset;
    const char *model_class;
    const char *position_class;
    const char *label_en;
} Study2WorldKind;

typedef struct Study2WorldKindState {
    ULONGLONG wrapper;
    ULONGLONG dictionary;
    ULONGLONG entries;
    ULONG scan_limit;
    ULONG cursor;
    ULONG generation;
    ULONG seen_key_count;
    LONG seen_keys[STUDY2_WORLD_MAX_MARKERS_PER_KIND];
    ULONG scanned;
    ULONG accepted;
    ULONG rejected_class;
    ULONG rejected_stale;
    ULONG rejected_position;
    ULONG duplicate_ids;
    ULONG capacity_rejects;
} Study2WorldKindState;

typedef struct Study2PublicLootState {
    ULONGLONG wrapper, dictionary, entries;
    ULONGLONG model_class, position_class;
    ULONG world_field_offset, position_field_offset;
    ULONG position_x_offset, position_y_offset, position_z_offset;
    ULONG scan_limit, cursor, generation, seen_key_count;
    LONG seen_keys[STUDY2_WORLD_MAX_MARKERS_PER_KIND];
    ULONG scanned, accepted, rejected, capacity_rejects;
    char position_field_name[32];
} Study2PublicLootState;

static const Study2WorldKind writer_study2_world_kinds[STUDY2_WORLD_KIND_COUNT] = {
    { 0, 32, 0, 0x020, 0x010, 0x028, 0x010, "ContainerModel", "PositionModel", "Container" },
    { 1, 33, 0, 0x028, 0x010, 0x028, 0x010, "AccessEntityModel", "PositionModel", "Access entity" },
    { 3, 34, 0, 0x038, 0x010, 0x028, 0x010, "LootModel", "InteractPositionModel", "Loot" },
    { 4, 35, 0, 0x040, 0x010, 0x028, 0x010, "VehicleLootModel", "InteractPositionModel", "Vehicle loot" },
    { 5, 36, 0, 0x048, 0x000, 0x038, 0x010, "DoorModel", "InteractPositionModel", "Door" },
    { 6, 37, 0, 0x058, 0x010, 0x028, 0x038, "VehicleModel", "VehicleTransformModel", "Vehicle" },
    { 7, 38, 0, 0x060, 0x010, 0x0C0, 0x038, "CarModel", "VehicleTransformModel", "Car" },
    { 8, 39, 0, 0x068, 0x010, 0x070, 0x038, "HelicopterModel", "VehicleTransformModel", "Helicopter" },
    { 12, 40, 0, 0x0C8, 0x018, 0x038, 0x010, "CargoModel", "InteractPositionModel", "Cargo" },
    { 16, 41, 0, 0x1A0, 0x010, 0x030, 0x018, "GrenadeModel", "GrenadeTransformModel", "Grenade" }
};

static const char *writer_study2_public_loot_fields[
    STUDY2_PUBLIC_LOOT_KIND_COUNT] = {
    "_loots", "_vehicleLoots", "_staticLootObjects", "_randomLootObjects",
    "_lootNodes", "_containers", "_furnitureLoots", "_buildingLoots",
    "_plotLoots", "_cashLootNodes", "_vehicleTrunks", "_cargos"
};

static const char *writer_study2_public_loot_labels[
    STUDY2_PUBLIC_LOOT_KIND_COUNT] = {
    "Loot", "Vehicle loot", "Static loot", "Random loot", "Loot node",
    "Container", "Furniture loot", "Building loot", "Plot loot",
    "Cash loot", "Vehicle trunk", "Cargo"
};

static Study2WorldKindState writer_study2_world_state[STUDY2_WORLD_KIND_COUNT];
static Study2PublicLootState writer_study2_public_loot_state[
    STUDY2_PUBLIC_LOOT_KIND_COUNT];
static Study2WorldLayerStats writer_study2_world_metrics[STUDY2_WORLD_KIND_COUNT];
static UCHAR writer_study2_marker_owner[ESP_LOOT_MARKER_CAPACITY];
static ULONG writer_study2_marker_generation[ESP_LOOT_MARKER_CAPACITY];
static LONG writer_study2_marker_key[ESP_LOOT_MARKER_CAPACITY];
static ULONGLONG writer_study2_marker_model[ESP_LOOT_MARKER_CAPACITY];
static ULONGLONG writer_study2_last_report_ms;
static ULONG writer_study2_last_scanned;
static ULONG writer_study2_last_accepted;
static ULONG writer_study2_last_class_rejects;
static ULONG writer_study2_last_stale_rejects;
static ULONG writer_study2_last_position_rejects;
static ULONG writer_study2_last_duplicate_ids;
static ULONG writer_study2_last_capacity_rejects;

static void writer_study2_remove_marker_at(ULONG index)
{
    ULONG last;
    if (index >= writer_loot_marker_count) return;
    last = writer_loot_marker_count - 1;
    if (index != last) {
        writer_loot_markers[index] = writer_loot_markers[last];
        writer_study2_marker_owner[index] = writer_study2_marker_owner[last];
        writer_study2_marker_generation[index] =
            writer_study2_marker_generation[last];
        writer_study2_marker_key[index] = writer_study2_marker_key[last];
        writer_study2_marker_model[index] = writer_study2_marker_model[last];
    }
    ZeroMemory(&writer_loot_markers[last], sizeof(writer_loot_markers[last]));
    writer_study2_marker_owner[last] = 0;
    writer_study2_marker_generation[last] = 0;
    writer_study2_marker_key[last] = 0;
    writer_study2_marker_model[last] = 0;
    writer_loot_marker_count = last;
}

static void writer_study2_clear_kind(UCHAR table_index)
{
    ULONG i = 0;
    while (i < writer_loot_marker_count) {
        if (writer_study2_marker_owner[i] == table_index)
            writer_study2_remove_marker_at(i);
        else
            ++i;
    }
}

static void writer_study2_clear_all(void)
{
    writer_loot_marker_count = 0;
    writer_rare_item_count = 0;
    ZeroMemory(writer_loot_markers, sizeof(writer_loot_markers));
    ZeroMemory(writer_study2_marker_owner, sizeof(writer_study2_marker_owner));
    ZeroMemory(writer_study2_marker_generation,
        sizeof(writer_study2_marker_generation));
    ZeroMemory(writer_study2_marker_key, sizeof(writer_study2_marker_key));
    ZeroMemory(writer_study2_marker_model,sizeof(writer_study2_marker_model));
    ZeroMemory(writer_study2_world_state, sizeof(writer_study2_world_state));
    ZeroMemory(writer_study2_public_loot_state,
        sizeof(writer_study2_public_loot_state));
    ZeroMemory(writer_study2_world_metrics,
        sizeof(writer_study2_world_metrics));
}

static void writer_study2_upsert_marker(const Study2WorldKind *kind,
    Study2WorldKindState *state, ULONGLONG model, LONG key, Vec3 position,
    float distance)
{
    ULONG i, per_kind = 0, found = 0xFFFFFFFFUL;
    LootMarkerState *marker;
    for (i = 0; i < writer_loot_marker_count; ++i) {
        if (writer_study2_marker_owner[i] == kind->table_index) ++per_kind;
        if (writer_study2_marker_model[i] == model) found = i;
    }
    if (found == 0xFFFFFFFFUL) {
        if (per_kind >= STUDY2_WORLD_MAX_MARKERS_PER_KIND ||
            writer_loot_marker_count >= ESP_LOOT_MARKER_CAPACITY) {
            state->capacity_rejects++;
            return;
        }
        found = writer_loot_marker_count++;
        ZeroMemory(&writer_loot_markers[found], sizeof(writer_loot_markers[found]));
    }
    if(writer_study2_marker_model[found]&&
        writer_study2_marker_owner[found]!=kind->table_index) {
        writer_loot_markers[found].pos=position;
        writer_loot_markers[found].dist=distance;
        return;
    }
    marker = &writer_loot_markers[found];
    marker->addr = model;
    marker->pos = position;
    marker->dist = distance;
    marker->kind = kind->marker_kind;
    marker->rarity = 255;
    marker->price = -1;
    marker->price_valid = 0;
    marker->is_key = 0;
    strcpy_s(marker->name, sizeof(marker->name), kind->label_en);
    writer_study2_marker_owner[found] = kind->table_index;
    writer_study2_marker_generation[found] = state->generation;
    writer_study2_marker_key[found] = key;
    writer_study2_marker_model[found] = model;
}

static int writer_study2_read_kind_header(ULONGLONG world,
    const Study2WorldKind *kind, Study2WorldKindState *state,
    ULONGLONG *wrapper_out, ULONGLONG *dictionary_out,
    ULONGLONG *entries_out, ULONG *count_out)
{
    ULONGLONG wrapper = 0, dictionary = 0, entries = 0;
    ULONGLONG wrapper_class = 0;
    ULONG count = 0, array_capacity = 0;
    char class_buffer[96] = "";

    if (!read_u64(world + kind->world_field_offset, &wrapper) ||
        !canonical(wrapper) || !read_u64(wrapper, &wrapper_class) ||
        !canonical(wrapper_class) ||
        !class_name(wrapper_class, class_buffer, sizeof(class_buffer)) ||
        strcmp(class_buffer, "WorldEntitiesSetModel") != 0 ||
        !read_u64(wrapper + 0x10, &dictionary) || !canonical(dictionary) ||
        !read_u64(dictionary + 0x18, &entries) || !canonical(entries) ||
        !read_exact(dictionary + 0x20, &count, sizeof(count)) ||
        !read_exact(entries + 0x18, &array_capacity, sizeof(array_capacity)) ||
        count > STUDY2_WORLD_MAX_ENTRIES ||
        array_capacity > STUDY2_WORLD_MAX_ENTRIES || count > array_capacity) {
        (void)state;
        return 0;
    }
    *wrapper_out = wrapper;
    *dictionary_out = dictionary;
    *entries_out = entries;
    *count_out = count;
    return 1;
}

static void writer_study2_clear_public_loot_kind(ULONG index)
{
    const UCHAR owner=(UCHAR)(32u+index);
    ULONG i=0;
    while(i<writer_loot_marker_count) {
        if(writer_study2_marker_owner[i]==owner)
            writer_study2_remove_marker_at(i);
        else ++i;
    }
}

static int writer_study2_public_loot_header(ULONGLONG world,
    ULONGLONG world_class,ULONG index,Study2PublicLootState *state,
    ULONGLONG *wrapper_out,ULONGLONG *dictionary_out,
    ULONGLONG *entries_out,ULONG *count_out)
{
    Field field;
    ULONG type_code=0,count=0,array_capacity=0;
    ULONGLONG wrapper=0,wrapper_class=0,dictionary=0,dictionary_class=0;
    ULONGLONG entries=0;
    char field_type[96]="?",class_buffer[96]="?";
    if(!state->world_field_offset) {
        /* T4: allow value types (structs); drop the reference-only check. */
        static const ULONG family_fallback_offsets[STUDY2_PUBLIC_LOOT_KIND_COUNT] = {
            0x38, /* _loots */
            0x40, /* _vehicleLoots */
            0x98, /* _staticLootObjects */
            0xA0, /* _randomLootObjects */
            0,    /* _lootNodes — resolved by FieldInfo */
            0x20, /* _containers */
            0x220,/* _furnitureLoots */
            0x238,/* _buildingLoots */
            0,    /* _plotLoots — resolved by FieldInfo */
            0x268,/* _cashLootNodes */
            0xC0, /* _vehicleTrunks */
            0xC8, /* _cargos */
        };
        int fi_ok=writer_field_info_by_name(world_class,
            writer_study2_public_loot_fields[index],&field,&type_code,
            field_type,sizeof(field_type));
        ULONG resolved_off = fi_ok && field.offset>=0x10 ? field.offset : 0;
        if(!resolved_off && index < STUDY2_PUBLIC_LOOT_KIND_COUNT)
            resolved_off = family_fallback_offsets[index];
        if(!resolved_off) {
            log_line("[LOOT:FIELD] name=%s resolved=n off=0 reason=%s.",
                writer_study2_public_loot_fields[index],
                fi_ok ? "offset-low" : "FieldInfo-not-found");
            return 0;
        }
        state->world_field_offset = resolved_off;
        log_line("[LOOT:CHAIN] family=%s off=0x%X type=%s resolved=y.",
            writer_study2_public_loot_fields[index], resolved_off,
            fi_ok && type_code==0x12 ? "ref" :
            fi_ok ? "valuetype" : "fallback");
    }
    if(!read_u64(world+state->world_field_offset,&wrapper)||
        !canonical(wrapper)||!read_u64(wrapper,&wrapper_class)||
        !canonical(wrapper_class)||
        !class_name(wrapper_class,class_buffer,sizeof(class_buffer)))
        return 0;
    if(strcmp(class_buffer,"WorldEntitiesSetModel")!=0) {
        static ULONG divergence_logged;
        if(index<32&&!(divergence_logged&(1u<<index))) {
            divergence_logged|=(1u<<index);
            log_line("[LOOT:FIELD] name=%s wrapper_class_divergence actual=%s expected=WorldEntitiesSetModel; accepting contract.",
                writer_study2_public_loot_fields[index],class_buffer);
        }
    }
    if(!read_u64(wrapper+0x10,&dictionary)||!canonical(dictionary)||
        !read_u64(dictionary,&dictionary_class)||!canonical(dictionary_class)||
        !class_name(dictionary_class,class_buffer,sizeof(class_buffer))||
        !strstr(class_buffer,"Dictionary")||
        !read_u64(dictionary+0x18,&entries)||!canonical(entries)||
        !read_exact(dictionary+0x20,&count,sizeof(count))||
        !read_exact(entries+0x18,&array_capacity,sizeof(array_capacity))||
        count>STUDY2_WORLD_MAX_ENTRIES||
        array_capacity>STUDY2_WORLD_MAX_ENTRIES||count>array_capacity)
        return 0;
    *wrapper_out=wrapper;
    *dictionary_out=dictionary;
    *entries_out=entries;
    *count_out=count;
    return 1;
}

/* T4: read PositionModel using DOUBLE (8-byte stride at +0x10/+0x18/+0x20). */
static int writer_read_position_double(ULONGLONG pos_model, Vec3 *out,
    int log_raw, const char *family)
{
    double x=0, y=0, z=0;
    if(!read_exact(pos_model+0x10,&x,8)||
       !read_exact(pos_model+0x18,&y,8)||
       !read_exact(pos_model+0x20,&z,8)) return 0;
    if(log_raw) {
        ULONGLONG rx=0,ry=0,rz=0;
        memcpy(&rx,&x,8); memcpy(&ry,&y,8); memcpy(&rz,&z,8);
        log_line("[LOOT:CHAIN] family=%s pos_model=0x%llX raw_x=%016llX raw_y=%016llX raw_z=%016llX dbl=(%.3f,%.3f,%.3f)",
            family,(unsigned long long)pos_model,
            (unsigned long long)rx,(unsigned long long)ry,(unsigned long long)rz,
            x,y,z);
    }
    out->x=(float)x; out->y=(float)y; out->z=(float)z;
    return isfinite(out->x)&&isfinite(out->y)&&isfinite(out->z);
}

/* Per-family chain: model → ... → PositionModel.  Returns the PositionModel ptr. */
static ULONGLONG writer_loot_family_position_model(ULONG index, ULONGLONG model)
{
    ULONGLONG p=0;
    switch(index) {
    case 0: /* _loots: lcd_pos 0x30 */
        if(!read_u64(model+0x30,&p)||!canonical(p)) return 0;
        return p;
    case 1: /* _vehicleLoots: try _position or PositionModel */
        if(read_u64(model+0x28,&p)&&canonical(p)) return p;
        return 0;
    case 2: /* _staticLootObjects: slo_desc 0x18 → slod_pos 0x30 */
        if(!read_u64(model+0x18,&p)||!canonical(p)) return 0;
        { ULONGLONG q=0; if(!read_u64(p+0x30,&q)||!canonical(q)) return 0; return q; }
    case 3: /* _randomLootObjects: rlo_item 0x18 → rlo_desc 0x20 → rlod_pos 0x24 */
        { ULONGLONG a=0,b=0,c=0;
          if(!read_u64(model+0x18,&a)||!canonical(a)) return 0;
          if(!read_u64(a+0x20,&b)||!canonical(b)) return 0;
          if(!read_u64(b+0x24,&c)||!canonical(c)) return 0;
          return c; }
    case 4: /* _lootNodes: lshd_pos 0x20 */
        if(!read_u64(model+0x20,&p)||!canonical(p)) return 0;
        return p;
    case 5: /* _containers: c_desc 0x18 → c_pos 0x28 */
        if(!read_u64(model+0x18,&p)||!canonical(p)) return 0;
        { ULONGLONG q=0; if(!read_u64(p+0x28,&q)||!canonical(q)) return 0; return q; }
    case 6: /* _furnitureLoots: fl_pos 0x18 */
        if(!read_u64(model+0x18,&p)||!canonical(p)) return 0;
        return p;
    case 7: /* _buildingLoots: try same path as loot */
        if(!read_u64(model+0x30,&p)||!canonical(p)) return 0;
        return p;
    case 8: /* _plotLoots: pc_pos 0x38 */
        if(!read_u64(model+0x38,&p)||!canonical(p)) return 0;
        return p;
    case 9: /* _cashLootNodes: lsd_pos 0x34 */
        if(!read_u64(model+0x34,&p)||!canonical(p)) return 0;
        return p;
    case 10: /* _vehicleTrunks: try 0x28 */
        if(read_u64(model+0x28,&p)&&canonical(p)) return p;
        return 0;
    case 11: /* _cargos: try 0x28 */
        if(read_u64(model+0x28,&p)&&canonical(p)) return p;
        return 0;
    default: return 0;
    }
}

static int writer_study2_public_loot_position(ULONG index,ULONGLONG model,
    Study2PublicLootState *state,Vec3 *position)
{
    static ULONG first_per_family[STUDY2_PUBLIC_LOOT_KIND_COUNT];
    int log_raw = first_per_family[index]==0;
    if(log_raw) first_per_family[index]=1;

    ULONGLONG pos_model = writer_loot_family_position_model(index, model);
    if(pos_model && writer_read_position_double(pos_model, position, log_raw,
            writer_study2_public_loot_fields[index]))
        return valid_position(*position);

    /* Fallback: original FieldInfo-based path */
    ULONGLONG model_class=0;
    if(!read_u64(model,&model_class)||!canonical(model_class)) return 0;
    if(state->model_class!=model_class||!state->position_field_offset) {
        state->model_class=model_class;
        state->position_field_offset=0;
        state->position_field_name[0]='\0';
        static const char *position_fields[]={
            "InteractPositionModel","PositionModel","_position","Position"};
        ULONG off=0; size_t chosen=0;
        for(;chosen<sizeof(position_fields)/sizeof(position_fields[0]);chosen++) {
            if(writer_field_offset_by_name(model_class,position_fields[chosen],&off)
                &&off>=0x10&&!(off&3)) break;
            off=0;
        }
        if(!off) return 0;
        state->position_field_offset=off;
        strncpy_s(state->position_field_name,sizeof(state->position_field_name),
            position_fields[chosen],_TRUNCATE);
    }
    ULONGLONG pm=0;
    return read_u64(model+state->position_field_offset,&pm)&&canonical(pm)&&
        writer_read_position_double(pm,position,0,writer_study2_public_loot_fields[index]);
}

static void writer_study2_upsert_public_loot(ULONG index,
    Study2PublicLootState *state,ULONGLONG model,LONG key,Vec3 position,
    float distance)
{
    const UCHAR owner=(UCHAR)(32u+index);
    ULONG same_kind=0,found=0xFFFFFFFFUL;
    for(ULONG i=0;i<writer_loot_marker_count;i++) {
        if(writer_study2_marker_owner[i]==owner) same_kind++;
        if(writer_study2_marker_model[i]==model) found=i;
    }
    if(found!=0xFFFFFFFFUL&&
        writer_study2_marker_owner[found]!=owner) {
        writer_loot_markers[found].pos=position;
        writer_loot_markers[found].dist=distance;
        return;
    }
    if(found==0xFFFFFFFFUL) {
        if(same_kind>=STUDY2_WORLD_MAX_MARKERS_PER_KIND||
            writer_loot_marker_count>=ESP_LOOT_MARKER_CAPACITY) {
            state->capacity_rejects++;
            return;
        }
        found=writer_loot_marker_count++;
        ZeroMemory(&writer_loot_markers[found],sizeof(writer_loot_markers[found]));
    }
    /* T4: rarity — model → desc +0x18 → rarity_desc +0x30 → cdsc_rare +0x20 */
    UCHAR rarity_val = 255;
    { ULONGLONG desc=0,rdesc=0; LONG r=0;
      if(read_u64(model+0x18,&desc)&&canonical(desc)&&
         read_u64(desc+0x30,&rdesc)&&canonical(rdesc)&&
         read_exact(rdesc+0x20,&r,4)&&r>=0&&r<=5)
          rarity_val=(UCHAR)r; }
    LootMarkerState *marker=&writer_loot_markers[found];
    marker->addr=model;
    marker->pos=position;
    marker->dist=distance;
    marker->kind=(UCHAR)(42u+index);
    marker->rarity=rarity_val;
    marker->price=-1;
    marker->price_valid=0;
    marker->is_key=0;
    strcpy_s(marker->name,sizeof(marker->name),
        writer_study2_public_loot_labels[index]);
    writer_study2_marker_owner[found]=owner;
    writer_study2_marker_generation[found]=state->generation;
    writer_study2_marker_key[found]=key;
    writer_study2_marker_model[found]=model;
}

static void writer_study2_refresh_public_loot(ULONGLONG world,
    ULONGLONG world_class)
{
    static ULONGLONG last_report_ms;
    ULONG accepted=0,rejected=0,active=0;
    for(ULONG index=0;index<STUDY2_PUBLIC_LOOT_KIND_COUNT;index++) {
        Study2PublicLootState *state=&writer_study2_public_loot_state[index];
        ULONGLONG wrapper=0,dictionary=0,entries=0;
        ULONG count=0;
        if(!writer_study2_public_loot_header(world,world_class,index,state,
                &wrapper,&dictionary,&entries,&count)) {
            rejected++;
            continue;
        }
        active++;
        const int identity_changed=state->wrapper!=wrapper||
            state->dictionary!=dictionary||state->entries!=entries;
        if(identity_changed) {
            writer_study2_clear_public_loot_kind(index);
            state->wrapper=wrapper;
            state->dictionary=dictionary;
            state->entries=entries;
            state->scan_limit=count;
            state->cursor=0;
            state->generation=1;
            state->seen_key_count=0;
        } else if(state->scan_limit!=count) {
            state->scan_limit=count;
            state->cursor=0;
            state->seen_key_count=0;
            if(state->generation==0xFFFFFFFFUL) state->generation=1;
            else state->generation++;
        }
        if(!state->scan_limit) {
            writer_study2_clear_public_loot_kind(index);
            state->cursor=0;
            continue;
        }
        if(state->cursor>=state->scan_limit) {
            state->cursor=0;
            state->seen_key_count=0;
            if(state->generation==0xFFFFFFFFUL) state->generation=1;
            else state->generation++;
        }
        ULONG processed=0;
        while(state->cursor<state->scan_limit&&
            processed<STUDY2_WORLD_BATCH_PER_KIND) {
            const ULONG slot=state->cursor++;
            const ULONGLONG entry=entries+0x20ULL+(ULONGLONG)slot*0x18ULL;
            LONG hash=-1,key=0;
            ULONGLONG model=0;
            Vec3 position={0};
            ++processed;
            ++state->scanned;
            if(!read_exact(entry,&hash,sizeof(hash))||hash<0||
                !read_exact(entry+0x08,&key,sizeof(key))||
                !read_u64(entry+0x10,&model)||!canonical(model)||
                (model&7)||!writer_study2_public_loot_position(index,model,
                    state,&position)) {
                state->rejected++;
                continue;
            }
            int duplicate_key=0;
            for(ULONG i=0;i<state->seen_key_count;i++)
                if(state->seen_keys[i]==key) { duplicate_key=1; break; }
            if(duplicate_key) continue;
            if(state->seen_key_count<STUDY2_WORLD_MAX_MARKERS_PER_KIND)
                state->seen_keys[state->seen_key_count++]=key;
            Vec3 origin=local_player_position_valid?local_player_position:
                camera_position;
            if(!valid_position(origin)) { state->rejected++; continue; }
            const float dx=position.x-origin.x,dy=position.y-origin.y,
                dz=position.z-origin.z;
            const float distance=sqrtf(dx*dx+dy*dy+dz*dz);
            if(!isfinite(distance)||distance>150.0f) {
                state->rejected++;
                continue;
            }
            writer_study2_upsert_public_loot(index,state,model,key,position,
                distance);
            state->accepted++;
            accepted++;
        }
        if(state->cursor>=state->scan_limit) {
            ULONGLONG check_wrapper=0,check_dictionary=0,check_entries=0;
            ULONG check_count=0;
            if(!writer_study2_public_loot_header(world,world_class,index,state,
                    &check_wrapper,&check_dictionary,&check_entries,&check_count)||
                check_wrapper!=wrapper||check_dictionary!=dictionary||
                check_entries!=entries||check_count!=state->scan_limit) {
                writer_study2_clear_public_loot_kind(index);
                state->wrapper=state->dictionary=state->entries=0;
                state->cursor=state->scan_limit=0;
                state->seen_key_count=0;
                continue;
            }
            const UCHAR owner=(UCHAR)(32u+index);
            ULONG i=0;
            while(i<writer_loot_marker_count) {
                if(writer_study2_marker_owner[i]==owner&&
                    writer_study2_marker_generation[i]!=state->generation)
                    writer_study2_remove_marker_at(i);
                else ++i;
            }
            state->seen_key_count=0;
            if(state->generation==0xFFFFFFFFUL) state->generation=1;
            else state->generation++;
            state->cursor=0;
        }
    }
    const ULONGLONG now=GetTickCount64();
    if(!last_report_ms||now-last_report_ms>=5000) {
        log_line("[OVERLAY:LOOT] loot_lists=%u loot_resolved=%lu loot_raw=%llu loot_dedup=%lu loot_rendered=%lu.",
            (unsigned)STUDY2_PUBLIC_LOOT_KIND_COUNT,active,
            (unsigned long long)accepted+(unsigned long long)rejected,
            accepted,accepted);
        /* T4: per-family count log */
        for(ULONG fi=0;fi<STUDY2_PUBLIC_LOOT_KIND_COUNT;fi++) {
            const Study2PublicLootState *fs=&writer_study2_public_loot_state[fi];
            ULONG vis=0;
            const UCHAR owner=(UCHAR)(32u+fi);
            for(ULONG mi=0;mi<writer_loot_marker_count;mi++)
                if(writer_study2_marker_owner[mi]==owner) vis++;
            log_line("[LOOT:COUNT] family=%s scan=%lu accepted=%lu rejected=%lu visible=%lu",
                writer_study2_public_loot_fields[fi],
                (unsigned long)fs->scanned,
                (unsigned long)fs->accepted,
                (unsigned long)fs->rejected,
                (unsigned long)vis);
        }
        last_report_ms=now;
    }
}

static void writer_study2_remove_stale_kind_markers(
    const Study2WorldKind *kind, const Study2WorldKindState *state)
{
    ULONG i = 0;
    while (i < writer_loot_marker_count) {
        if (writer_study2_marker_owner[i] == kind->table_index &&
            writer_study2_marker_generation[i] != state->generation)
            writer_study2_remove_marker_at(i);
        else
            ++i;
    }
}

static void writer_refresh_study2_world_markers(void)
{
    static ULONGLONG cached_battle_model, cached_entities_model;
    static ULONGLONG cached_entities_class, cached_world, cached_world_class;
    static ULONG world_offset;
    ULONGLONG world = 0, world_class = 0;
    char world_class_name[96] = "";

    writer_rare_item_count = 0;
    if (!canonical(entities_model) || !canonical(battle_entities_class)) {
        writer_study2_clear_all();
        goto report;
    }
    if (cached_battle_model != battle_model ||
        cached_entities_model != entities_model ||
        cached_entities_class != battle_entities_class) {
        cached_battle_model = battle_model;
        cached_entities_model = entities_model;
        cached_entities_class = battle_entities_class;
        cached_world = 0;
        cached_world_class = 0;
        world_offset = 0;
        writer_study2_clear_all();
    }
    if (!world_offset && !field_offset_by_name(battle_entities_class,
            "_worldEntitiesModel", &world_offset, NULL, 0)) {
        writer_study2_clear_all();
        goto report;
    }
    if (!read_u64(entities_model + world_offset, &world) ||
        !canonical(world) || !read_u64(world, &world_class) ||
        !canonical(world_class) ||
        !class_name(world_class, world_class_name, sizeof(world_class_name)) ||
        strcmp(world_class_name, "WorldEntitiesModel") != 0) {
        writer_study2_clear_all();
        goto report;
    }
    if (cached_world != world || cached_world_class != world_class) {
        cached_world = world;
        cached_world_class = world_class;
        writer_study2_clear_all();
    }

    for (ULONG n = 0; n < STUDY2_WORLD_KIND_COUNT; ++n) {
        const Study2WorldKind *kind = &writer_study2_world_kinds[n];
        Study2WorldKindState *state = &writer_study2_world_state[n];
        ULONGLONG wrapper = 0, dictionary = 0, entries = 0;
        ULONG scan_limit = 0, processed = 0;
        ULONG batch_limit = STUDY2_WORLD_BATCH_PER_KIND;
        /* Vehicle transforms move continuously. Spend a larger bounded batch
           on those three typed dictionaries so a moving car is not left at an
           old elevation while slower world layers finish their sweep. */
        if (kind->marker_kind >= 37 && kind->marker_kind <= 39)
            batch_limit = 64;
        if (!writer_study2_read_kind_header(world, kind, state,
                &wrapper, &dictionary, &entries, &scan_limit)) {
            if (state->wrapper || state->dictionary || state->entries)
                writer_study2_clear_kind(kind->table_index);
            ZeroMemory(state, sizeof(*state));
            ZeroMemory(&writer_study2_world_metrics[n],
                sizeof(writer_study2_world_metrics[n]));
            continue;
        }
        if (state->wrapper != wrapper || state->dictionary != dictionary ||
            state->entries != entries || state->scan_limit != scan_limit) {
            writer_study2_clear_kind(kind->table_index);
            state->wrapper = wrapper;
            state->dictionary = dictionary;
            state->entries = entries;
            state->scan_limit = scan_limit;
            state->cursor = 0;
            state->generation = 1;
            state->seen_key_count = 0;
        }
        if (!scan_limit) {
            writer_study2_clear_kind(kind->table_index);
            state->cursor = 0;
            state->seen_key_count = 0;
            ZeroMemory(&writer_study2_world_metrics[n],
                sizeof(writer_study2_world_metrics[n]));
            continue;
        }
        if (state->cursor >= scan_limit) {
            state->cursor = 0;
            state->seen_key_count = 0;
            if (state->generation == 0xFFFFFFFFUL) state->generation = 1;
            else ++state->generation;
        }

        while (state->cursor < scan_limit &&
            processed < batch_limit) {
            const ULONG slot = state->cursor++;
            const ULONGLONG entry = entries + 0x20ULL +
                (ULONGLONG)slot * 0x18ULL;
            LONG hash = -1, key = 0, model_id = 0;
            ULONGLONG model = 0, model_class = 0;
            ULONGLONG position_model = 0, position_class = 0;
            char actual_model[96] = "", actual_position[96] = "";
            Vec3 position = { 0, 0, 0 };
            Vec3 origin = local_player_position;
            float dx, dy, dz, distance;
            int duplicate = 0;

            ++processed;
            ++state->scanned;
            if (!read_exact(entry, &hash, sizeof(hash)) || hash < 0 ||
                !read_exact(entry + 0x08, &key, sizeof(key)) ||
                !read_u64(entry + 0x10, &model) || !canonical(model) ||
                (model & 7) || !read_u64(model, &model_class) ||
                !canonical(model_class) ||
                !class_name(model_class, actual_model, sizeof(actual_model)) ||
                strcmp(actual_model, kind->model_class) != 0) {
                ++state->rejected_class;
                continue;
            }
            if (kind->identity_offset) {
                if (!read_exact(model + kind->identity_offset, &model_id,
                        sizeof(model_id)) || model_id != key) {
                    ++state->rejected_stale;
                    continue;
                }
            }
            for (ULONG k = 0; k < state->seen_key_count; ++k) {
                if (state->seen_keys[k] == key) {
                    duplicate = 1;
                    break;
                }
            }
            if (duplicate) {
                ++state->duplicate_ids;
                continue;
            }
            if (!read_u64(model + kind->position_model_offset,
                    &position_model) || !canonical(position_model) ||
                !read_u64(position_model, &position_class) ||
                !canonical(position_class) ||
                !class_name(position_class, actual_position,
                    sizeof(actual_position)) ||
                strcmp(actual_position, kind->position_class) != 0 ||
                !read_vec3(position_model + kind->position_value_offset,
                    &position) || !valid_position(position)) {
                ++state->rejected_position;
                continue;
            }
            if (!local_player_position_valid || !valid_position(origin)) {
                if (writer_camera_output_valid &&
                    valid_position(camera_position))
                    origin = camera_position;
                else {
                    ++state->rejected_position;
                    continue;
                }
            }
            dx = position.x - origin.x;
            dy = position.y - origin.y;
            dz = position.z - origin.z;
            distance = sqrtf(dx * dx + dy * dy + dz * dz);
            if (!isfinite(distance)) {
                ++state->rejected_position;
                continue;
            }
            if (state->seen_key_count < STUDY2_WORLD_MAX_MARKERS_PER_KIND)
                state->seen_keys[state->seen_key_count++] = key;
            writer_study2_upsert_marker(kind, state, model, key,
                position, distance);
            ++state->accepted;
        }

        if (state->cursor >= scan_limit) {
            ULONGLONG check_wrapper = 0, check_dictionary = 0, check_entries = 0;
            ULONG check_count = 0;
            if (!writer_study2_read_kind_header(world, kind, state,
                    &check_wrapper, &check_dictionary, &check_entries,
                    &check_count) || check_wrapper != wrapper ||
                check_dictionary != dictionary || check_entries != entries ||
                check_count != scan_limit) {
                writer_study2_clear_kind(kind->table_index);
                state->cursor = 0;
                state->seen_key_count = 0;
                ZeroMemory(&writer_study2_world_metrics[n],
                    sizeof(writer_study2_world_metrics[n]));
                continue;
            }
            writer_study2_remove_stale_kind_markers(kind, state);
            state->seen_key_count = 0;
            if (state->generation == 0xFFFFFFFFUL) state->generation = 1;
            else ++state->generation;
            state->cursor = 0;
        }
        ULONG marker_total = 0;
        for (ULONG m = 0; m < writer_loot_marker_count; ++m)
            if (writer_study2_marker_owner[m] == kind->table_index)
                ++marker_total;
        writer_study2_world_metrics[n].entry_count = scan_limit;
        writer_study2_world_metrics[n].scan_cursor = state->cursor;
        writer_study2_world_metrics[n].positioned_markers = marker_total;
        writer_study2_last_scanned += state->scanned;
        writer_study2_last_accepted += state->accepted;
        writer_study2_last_class_rejects += state->rejected_class;
        writer_study2_last_stale_rejects += state->rejected_stale;
        writer_study2_last_position_rejects += state->rejected_position;
        writer_study2_last_duplicate_ids += state->duplicate_ids;
        writer_study2_last_capacity_rejects += state->capacity_rejects;
        state->scanned = state->accepted = state->rejected_class = 0;
        state->rejected_stale = state->rejected_position = 0;
        state->duplicate_ids = state->capacity_rejects = 0;
    }

    if(canonical(world)&&canonical(world_class))
        writer_study2_refresh_public_loot(world,world_class);

report:
    {
        const ULONGLONG now = GetTickCount64();
        if (!writer_study2_last_report_ms ||
            now - writer_study2_last_report_ms >= 5000) {
            log_line("[OVERLAY:STUDY2:WORLD] world=%p markers=%lu scanned=%lu accepted=%lu rejected(class=%lu stale=%lu position=%lu duplicate=%lu capacity=%lu); metadata-only families remain coverage-only.",
                (void *)(uintptr_t)cached_world, writer_loot_marker_count,
                writer_study2_last_scanned, writer_study2_last_accepted,
                writer_study2_last_class_rejects,
                writer_study2_last_stale_rejects,
                writer_study2_last_position_rejects,
                writer_study2_last_duplicate_ids,
                writer_study2_last_capacity_rejects);
            writer_study2_last_report_ms = now;
            writer_study2_last_scanned = writer_study2_last_accepted = 0;
            writer_study2_last_class_rejects = writer_study2_last_stale_rejects = 0;
            writer_study2_last_position_rejects = writer_study2_last_duplicate_ids = 0;
            writer_study2_last_capacity_rejects = 0;
        }
    }
}
