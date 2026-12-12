static bool study2_role_enabled(UCHAR role,uint32_t index)
{
    const bool any_role_filter=g_show_role_cop||g_show_role_robber||
        g_show_role_citizen||g_show_role_settler||g_show_role_prisoner||
        g_show_role_clan_member||g_show_role_hubber||g_show_role_unknown;
    return !any_role_filter||esp_role_visible(role,index);
}

static void study2_copy_text(char *out,size_t capacity,const char *in)
{
    if(!out||!capacity) return;
    out[0]=0;
    if(in&&in[0]) strncpy_s(out,capacity,in,_TRUNCATE);
}

static float study2_world_distance(Vec3 a,Vec3 b)
{
    const float dx=a.x-b.x,dy=a.y-b.y,dz=a.z-b.z;
    return sqrtf(dx*dx+dy*dy+dz*dz);
}

static uint64_t study2_pose_rig_signature(const LivePoseRecord &record,
    const PoseRig &rig)
{
    uint64_t hash=1469598103934665603ULL;
    const uint64_t identity[]={record.rig_identity,
        (uint64_t)record.rig_generation,rig.count};
    for(uint64_t value:identity) {
        hash^=value;
        hash*=1099511628211ULL;
    }
    const uint32_t count=std::min((uint32_t)rig.count,
        study2::kJointCount);
    for(uint32_t joint=0;joint<count;joint++) {
        hash^=rig.parent[joint];
        hash*=1099511628211ULL;
    }
    return hash?hash:1;
}

static ImU32 study2_role_color(UCHAR role)
{
    return ImGui::ColorConvertFloat4ToU32(esp_role_color(role));
}

static void draw_study2_esp(ImDrawList *draw_list,uint64_t now_ms)
{
    if(!draw_list||!g_esp_enabled||!g_have_actor_state||!g_abi_ok) return;
    if(!projection_draw_ready()) return;
    study2::Actor *actors=g_study2_actors;
    study2::Marker *markers=g_study2_markers;
    memset(actors,0,sizeof(g_study2_actors));
    memset(markers,0,sizeof(g_study2_markers));

    uint32_t actor_count=0,marker_count=0;
    uint32_t pose_joined=0,head_anchors=0,pose_identity_misses=0;
    uint32_t pose_valid_actors=0;
    uint64_t pose_age_max_ms=0;
    float pose_root_delta_max_m=0.0f;
    const uint32_t source_count=std::min(g_actor_state.entity_count,
        (uint32_t)ESP_ACTOR_CAPACITY);
    const bool local_origin_valid=g_actor_state.has_local&&
        finite_vec(g_actor_state.local_pos)&&
        (fabsf(g_actor_state.local_pos.x)>0.01f||
         fabsf(g_actor_state.local_pos.y)>0.01f||
         fabsf(g_actor_state.local_pos.z)>0.01f);
    for(uint32_t i=0;i<source_count&&actor_count<study2::kMaxActors;i++) {
        const auto &source=g_actor_state.e[i];
        const UCHAR role=g_copy.role[i];
        float actor_distance=source.dist;
        bool actor_distance_valid=source.has_distance!=0&&
            isfinite(actor_distance)&&actor_distance>=0.0f;
        if(!actor_distance_valid&&local_origin_valid&&finite_vec(source.pos)) {
            const float dx=source.pos.x-g_actor_state.local_pos.x;
            const float dy=source.pos.y-g_actor_state.local_pos.y;
            const float dz=source.pos.z-g_actor_state.local_pos.z;
            const float derived=sqrtf(dx*dx+dy*dy+dz*dz);
            if(isfinite(derived)) {
                actor_distance=derived;
                actor_distance_valid=true;
            }
        }
        if(!source.addr||!finite_vec(source.pos)||
            (actor_distance_valid&&actor_distance>g_esp_render_distance)||
            (!g_show_local&&source.is_local)||
            (!g_show_dead&&g_copy.downed[i]==3)||
            (!g_show_downed&&g_copy.downed[i]==2)||
            (!g_show_in_vehicle&&g_copy.in_vehicle[i]==2)||
            (g_esp_hide_teammates&&g_copy.same_party[i])||
            !study2_role_enabled(role,i)) continue;

        study2::Actor &actor=actors[actor_count++];
        actor.identity=source.addr;
        actor.entity_id=source.entity_id;
        actor.root=study2::Vec3{source.pos.x,source.pos.y,source.pos.z};
        actor.distance_valid=actor_distance_valid;
        actor.distance_m=actor.distance_valid?actor_distance:0.0f;
        actor.local=source.is_local!=0;
        actor.role=role;
        actor.state=g_copy.downed[i]==2?2:g_copy.downed[i]==3?3:
            g_copy.downed[i]==1?1:0;
        actor.in_vehicle=g_copy.in_vehicle[i]==2?1:0;
        const float vehicle_dx=source.pos.x-g_copy.vehicle_position[i].x;
        const float vehicle_dy=source.pos.y-g_copy.vehicle_position[i].y;
        const float vehicle_dz=source.pos.z-g_copy.vehicle_position[i].z;
        const float vehicle_delta_sq=vehicle_dx*vehicle_dx+
            vehicle_dy*vehicle_dy+vehicle_dz*vehicle_dz;
        if(actor.in_vehicle&&g_copy.vehicle_position_valid[i]&&
            finite_vec(g_copy.vehicle_position[i])&&
            isfinite(vehicle_delta_sq)&&vehicle_delta_sq<=144.0f) {
            actor.vehicle_root=study2::Vec3{
                g_copy.vehicle_position[i].x,
                g_copy.vehicle_position[i].y,
                g_copy.vehicle_position[i].z};
            actor.vehicle_root_valid=true;
        }
        actor.color=g_role_colors&&role>=1&&role<=7?study2_role_color(role):
            ImGui::ColorConvertFloat4ToU32(g_individual_esp_colors?
                g_esp_feature_colors[ESP_COLOR_BOX]:
                ImVec4(0.66f,0.34f,0.94f,1.0f));
        if(g_copy.health[i].state==1) {
            actor.health=g_copy.health[i].value;
            actor.health_max=g_copy.health[i].maximum;
        }
        if(g_copy.armor[i].state==1) {
            actor.armor=g_copy.armor[i].value;
            actor.armor_max=g_copy.armor[i].maximum;
        }
        actor.armor_item_state=g_copy.armor[i].presence_state;

        /* An entity without a nickname is a bot or the local player: it is
           drawn without a name. A synthesized "#<entity id>" was never a
           player name and only showed up when the nickname route failed. */
        /* Role label is now drawn as a separate badge — don't append to name */
        study2_copy_text(actor.name,sizeof(actor.name),g_copy.nickname[i]);
        study2_copy_text(actor.weapon,sizeof(actor.weapon),g_copy.weapon[i]);

        const PoseIdentity key={source.addr,source.entity_id};
        auto pose_it=g_pose_records.find(key);
        if(pose_it==g_pose_records.end()) pose_identity_misses++;
        else pose_joined++;
        if(source.has_head&&finite_vec(source.head)) {
            actor.head=study2::Vec3{source.head.x,source.head.y,source.head.z};
            actor.has_head=true;
        }
        if(pose_it==g_pose_records.end()) {
            actor.pose.valid=false;
            actor.pose.skel_reason=1;
            continue;
        }
        const LivePoseRecord &record=pose_it->second;
        if(record.addr!=source.addr||record.entity_id!=source.entity_id) {
            pose_identity_misses++;
            actor.pose.valid=false;
            actor.pose.skel_reason=1;
            continue;
        }
        if(record.updated_ms&&now_ms>=record.updated_ms) {
            const uint64_t pose_age=now_ms-record.updated_ms;
            pose_age_max_ms=std::max(pose_age_max_ms,pose_age);
        }
        float pose_root_delta=std::numeric_limits<float>::infinity();
        if(record.root_valid&&finite_vec(record.root_at_sample)) {
            const float dx=source.pos.x-record.root_at_sample.x;
            const float dy=source.pos.y-record.root_at_sample.y;
            const float dz=source.pos.z-record.root_at_sample.z;
            const float delta_sq=dx*dx+dy*dy+dz*dz;
            if(isfinite(delta_sq)&&delta_sq>=0.0f) {
                pose_root_delta=sqrtf(delta_sq);
                pose_root_delta_max_m=std::max(pose_root_delta_max_m,
                    pose_root_delta);
            }
        }
        const float root_delta_limit=g_copy.in_vehicle[i]==2?2.5f:0.75f;
        if(!isfinite(pose_root_delta)||pose_root_delta>root_delta_limit) {
            actor.pose.valid=false;
            actor.pose.skel_reason=4;
            actor.has_head=false;
            actor.head_sampled_ms=0;
            pose_identity_misses++;
            continue;
        }
        if(actor.has_head&&pose_root_delta<=0.75f&&record.has_head&&
            record.head_updated_ms&&now_ms>=record.head_updated_ms&&
            now_ms-record.head_updated_ms<=kPoseSnapshotWindowMs) {
            actor.head_sampled_ms=record.head_updated_ms;
            head_anchors++;
        } else actor.has_head=false;
        if(actor.has_head&&record.root_valid&&finite_vec(record.root_at_sample)) {
            const float dx=source.pos.x-record.root_at_sample.x;
            const float dy=source.pos.y-record.root_at_sample.y;
            const float dz=source.pos.z-record.root_at_sample.z;
            const float root_delta=sqrtf(dx*dx+dy*dy+dz*dz);
            if(isfinite(root_delta)&&root_delta<=0.75f&&
                finite_vec(record.head)) {
                actor.head=study2::Vec3{record.head.x+dx,
                    record.head.y+dy,record.head.z+dz};
            } else actor.has_head=false;
        }
        if(!g_copy.pose_valid[i]) {
            actor.pose.valid=false;
            actor.pose.skel_reason=1;
            continue;
        }
        const PoseRig &rig=g_copy.bones[i];
        const bool fresh=record.updated_ms&&now_ms>=record.updated_ms&&
            now_ms-record.updated_ms<kPoseSnapshotWindowMs;
        if(!fresh||!record.valid||rig.fallback||
            rig.count<2||rig.count>ESP_BONE_CAPACITY) {
            actor.pose.valid=false;
            actor.pose.skel_reason=fresh?2:3;
            continue;
        }
        actor.pose.valid=true;
        actor.pose.sampled_ms=record.updated_ms;
        actor.pose.rig_identity=study2_pose_rig_signature(record,rig);
        actor.pose.rig_generation=record.rig_generation;
        pose_valid_actors++;
        const uint32_t copy_count=std::min((uint32_t)rig.count,
            study2::kJointCount);
        actor.pose.valid_mask=rig.valid_mask&((1u<<copy_count)-1u);
        for(uint32_t joint=0;joint<copy_count;joint++) {
            actor.pose.world[joint]=study2::Vec3{rig.position[joint].x,
                rig.position[joint].y,rig.position[joint].z};
            actor.pose.parent[joint]=rig.parent[joint];
        }
        if(pose_valid_actors<=6) {
            static uint64_t last_joint_dump_ms=0;
            if(!last_joint_dump_ms||now_ms-last_joint_dump_ms>=3000) {
                if(pose_valid_actors==1) last_joint_dump_ms=now_ms;
                const uint32_t vm=rig.valid_mask;
                uint32_t segs=0;
                for(uint32_t child=0;child<study2::kJointCount;child++) {
                    const uint32_t p=rig.parent[child];
                    if(p>=study2::kJointCount||p==child||
                        child==4||child==5) continue;
                    if(!(vm&(1u<<child))||!(vm&(1u<<p))) continue;
                    const float dx=rig.position[child].x-rig.position[p].x;
                    const float dy=rig.position[child].y-rig.position[p].y;
                    const float dz=rig.position[child].z-rig.position[p].z;
                    if(sqrtf(dx*dx+dy*dy+dz*dz)>250.0f) continue;
                    segs++;
                }
                char ptext[3*study2::kJointCount+1]={0};
                size_t po=0;
                for(uint32_t j=0;j<study2::kJointCount;j++)
                    po+=_snprintf_s(ptext+po,sizeof(ptext)-po,_TRUNCATE,
                        "%02X",rig.parent[j]);
                log_line("[POSE:SEGS] addr=0x%llX dist=%.1f mask=0x%X count=%u segs=%u parents=%s.",
                    (unsigned long long)source.addr,actor_distance,vm,
                    rig.count,segs,ptext);
            }
        }
    }

    uint64_t marker_seen[2048]={};
    const auto item_distance=[&](Vec3 position)->float {
        if(local_origin_valid)
            return study2_world_distance(position,g_actor_state.local_pos);
        return -1.0f;
    };
    const auto item_icon=[&](const char *name,uint8_t category,
        bool is_key)->study2::MarkerIconKind {
        if(is_key) return study2::MARKER_ICON_KEY;
        const study2::MarkerIconKind named=study2::MarkerIconForName(name);
        if(named!=study2::MARKER_ICON_GENERIC_ITEM) return named;
        return study2::MarkerIconForCategory(category);
    };
    const auto add_marker=[&](uint64_t identity,Vec3 position,float distance,
        bool distance_valid,ImU32 color,const char *label,
        const char *item_name,study2::MarkerIconKind icon_kind)->bool {
        if(!identity||marker_count>=study2::kMaxMarkers||
            !finite_vec(position)||
            (distance_valid&&(!isfinite(distance)||distance<0.0f||
                distance>g_world_range_m))) return false;
        uint64_t hash=identity;
        hash^=hash>>33; hash*=0xff51afd7ed558ccdULL;
        hash^=hash>>33; hash*=0xc4ceb9fe1a85ec53ULL;
        hash^=hash>>33;
        const uint32_t start=(uint32_t)hash&2047u;
        bool inserted=false;
        for(uint32_t probe=0;probe<2048;probe++) {
            const uint32_t slot=(start+probe)&2047u;
            if(marker_seen[slot]==identity) return false;
            if(marker_seen[slot]==0) {
                marker_seen[slot]=identity;
                inserted=true;
                break;
            }
        }
        if(!inserted) return false;
        study2::Marker &marker=markers[marker_count++];
        marker.identity=identity;
        marker.world=study2::Vec3{position.x,position.y,position.z};
        marker.distance_m=distance_valid?distance:-1.0f;
        marker.color=color;
        marker.valid=true;
        marker.distance_valid=distance_valid;
        marker.icon_kind=icon_kind;
        study2_copy_text(marker.item_name,sizeof(marker.item_name),item_name);
        study2_copy_text(marker.label,sizeof(marker.label),label);
        if(g_world_show_distance&&distance_valid) {
            const size_t used=strlen(marker.label);
            if(used<sizeof(marker.label)-1)
                _snprintf_s(marker.label+used,sizeof(marker.label)-used,
                    _TRUNCATE," %.0fm",distance);
        }
        return true;
    };

    static const char *world_labels[10]={"Container","Access","Loot",
        "Vehicle loot","Door","Vehicle","Car","Helicopter",
        "Cargo","Grenade"};
    static const ImU32 world_colors[10]={
        IM_COL32(183,111,255,255),IM_COL32(77,184,255,255),
        IM_COL32(255,190,72,255),IM_COL32(255,142,72,255),
        IM_COL32(188,196,210,255),IM_COL32(68,226,219,255),
        IM_COL32(109,228,145,255),IM_COL32(255,102,127,255),
        IM_COL32(245,221,86,255),IM_COL32(255,92,222,255)};
    if(g_show_loot_markers) {
        const uint32_t count=std::min(g_copy.loot_marker_count,
            (uint32_t)ESP_LOOT_MARKER_CAPACITY);
        for(uint32_t i=0;i<count;i++) {
            const LootMarkerState &item=g_copy.loot_markers[i];
            if(!item.addr||!finite_vec(item.pos)) continue;
            const float distance=item_distance(item.pos);
            const bool distance_valid=isfinite(distance)&&distance>=0.0f;
            if(distance_valid&&distance>g_world_range_m) continue;
            char label[96]={};
            ImU32 color=0;
            if(item.kind>=32&&item.kind<42) {
                const uint32_t category=(uint32_t)item.kind-32u;
                if(!g_study2_world_layers[category]||
                    (category==0&&distance_valid&&distance>25.0f)) continue;
                study2_copy_text(label,sizeof(label),world_labels[category]);
                color=world_colors[category];
            } else if(item.kind>=42&&item.kind<54) {
                study2_copy_text(label,sizeof(label),item.name);
                color=world_colors[2];
            } else if(item.kind==4) {
                if(!g_show_dead_loot) continue;
                study2_copy_text(label,sizeof(label),ui("Loot de jogador",
                    "Player loot"));
                color=IM_COL32(255,85,100,255);
            } else if(item.is_key) {
                if(!g_show_keys) continue;
                _snprintf_s(label,sizeof(label),_TRUNCATE,"%s %s",
                    ui("Chave","Key"),item.name);
                color=IM_COL32(255,92,72,255);
            } else {
                if(!item.price_valid||item.price<0||item.rarity<1||
                    item.rarity>6||!rarity_visible(item.rarity)) continue;
                static const char *rarity_pt[]={"?","COMUM","INCOMUM",
                    "RARO","EPICO","LENDARIO","EXOTICO"};
                static const char *rarity_en[]={"?","COMMON","UNCOMMON",
                    "RARE","EPIC","LEGENDARY","EXOTIC"};
                const uint8_t rarity=item.rarity;
                char price[32]={};
                format_price(item.price,price,sizeof(price));
                _snprintf_s(label,sizeof(label),_TRUNCATE,"%s %s  %s",
                    g_language==0?rarity_pt[rarity]:rarity_en[rarity],
                    item.name,price);
                color=ImGui::ColorConvertFloat4ToU32(
                    g_loot_rarity_colors[rarity]);
            }
            add_marker(item.addr,item.pos,distance,distance_valid,color,label,
                item.name,
                item.kind>=32&&item.kind<42?
                    study2::MarkerIconForWorldKind(item.kind):
                    item_icon(item.name,255,item.is_key!=0));
        }

        const uint32_t rare_count=std::min(g_copy.rare_item_count,
            (uint32_t)ESP_RARE_ITEM_CAPACITY);
        for(uint32_t i=0;i<rare_count;i++) {
            const RareItemState &item=g_copy.rare_items[i];
            if(!item.addr||!finite_vec(item.pos)||!item.price_valid||
                item.price<0||item.rarity<1||item.rarity>6||
                !rarity_visible(item.rarity)) continue;
            static const char *rarity_pt[]={"?","COMUM","INCOMUM","RARO",
                "EPICO","LENDARIO","EXOTICO"};
            static const char *rarity_en[]={"?","COMMON","UNCOMMON","RARE",
                "EPIC","LEGENDARY","EXOTIC"};
            const uint8_t rarity=item.rarity;
            char label[96]={};
            char price[32]={};
            format_price(item.price,price,sizeof(price));
            _snprintf_s(label,sizeof(label),_TRUNCATE,"%s %s  %s",
                g_language==0?rarity_pt[rarity]:rarity_en[rarity],item.name,
                price);
            const float distance=item_distance(item.pos);
            const bool distance_valid=isfinite(distance)&&distance>=0.0f;
            if(distance_valid&&distance>g_world_range_m) continue;
            add_marker(item.addr,item.pos,distance,distance_valid,
                ImGui::ColorConvertFloat4ToU32(g_loot_rarity_colors[rarity]),
                label,item.name,item_icon(item.name,5,false));
        }
    }

    if(g_ground_items_enabled&&g_actor_state.has_local) {
        static const char *category_pt[ESP_LOOT_CATEGORY_COUNT]={
            "ARMA","MUNICAO","CURA","ARMADURA","CAIXA","ITEM","VALIOSO"};
        static const char *category_en[ESP_LOOT_CATEGORY_COUNT]={
            "WEAPON","AMMO","MED","ARMOR","CONTAINER","ITEM","VALUABLE"};
        const uint32_t count=std::min(g_actor_state.ground_item_count,
            (uint32_t)ESP_MAX_LOOT);
        for(uint32_t i=0;i<count;i++) {
            const GroundItemState &item=g_actor_state.ground_items[i];
            if(!item.addr||!item.vis||item.cat>=ESP_LOOT_CATEGORY_COUNT||
                !g_ground_item_category[item.cat]||!finite_vec(item.pos)||
                !ground_rarity_visible(item.rarity)) continue;
            const float distance=study2_world_distance(item.pos,
                g_actor_state.local_pos);
            if(!isfinite(distance)||distance>g_world_range_m) continue;
            const char *name=ground_name_is_placeholder(item.name)?
                ground_rarity_name(item.rarity):item.name;
            char label[96]={};
            _snprintf_s(label,sizeof(label),_TRUNCATE,"%s %s",
                g_language==0?category_pt[item.cat]:category_en[item.cat],name);
            add_marker(item.addr,item.pos,distance,true,
                ImGui::ColorConvertFloat4ToU32(
                    ground_rarity_color(item.rarity,item.cat)),label,
                item.name,item_icon(item.name,item.cat,(item.flags&1u)!=0));
        }
    }

    study2::Frame frame{};
    frame.camera=g_study2_camera;
    frame.actors=actors;
    frame.actor_count=actor_count;
    frame.markers=markers;
    frame.marker_count=marker_count;
    frame.local_position=study2::Vec3{g_actor_state.local_pos.x,
        g_actor_state.local_pos.y,g_actor_state.local_pos.z};
    frame.local_position_valid=g_actor_state.has_local&&
        finite_vec(g_actor_state.local_pos);
    frame.local_forward=study2::Vec3{g_actor_state.cam_fwd.x,
        g_actor_state.cam_fwd.y,g_actor_state.cam_fwd.z};

    study2::Settings settings{};
    settings.enabled=true;
    settings.boxes=g_boxes;
    settings.skeleton=g_skeleton_mode==SKEL_FULL||
        g_skeleton_mode==SKEL_SIMPLE||g_skeleton_mode==SKEL_HEAD_ONLY;
    settings.skeleton_mode=g_skeleton_mode;
    settings.head_dot=g_show_head_dot;
    settings.names=g_names;
    settings.weapons=g_weapons;
    settings.weapon_icons=g_weapon_icons;
    settings.weapon_icon_size=g_weapon_icon_size;
    settings.distance=g_distance;
    settings.health=g_show_health_bar;
    settings.armor=g_show_armor_bar;
    settings.state_labels=g_show_states;
    settings.vehicle_state_label=g_show_vehicle_state;
    settings.view_angles=g_show_local_view_angles;
    settings.show_local=g_show_local;
    settings.show_downed=g_show_downed;
    settings.show_dead=g_show_dead;
    settings.show_vehicle=g_show_in_vehicle;
    settings.adaptive_boxes=g_adaptive_boxes;
    settings.offscreen_arrows=g_show_offscreen;
    settings.radar=g_radar_enabled;
    settings.marker_labels=g_world_show_labels;
    settings.radar_rotate=g_radar_rotate;
    settings.box_fill=g_box_fill;
    settings.radar_x=(int)g_radar_x;
    settings.radar_y=(int)g_radar_y;
    settings.radar_size=g_radar_size;
    settings.radar_opacity=g_radar_opacity;
    settings.box_style=g_box_style;
    settings.name_position=g_esp_label_position[LABEL_NAME];
    settings.weapon_position=g_esp_label_position[LABEL_WEAPON];
    settings.distance_position=g_esp_label_position[LABEL_DISTANCE];
    settings.max_distance_m=g_esp_render_distance;
    settings.offscreen_range_m=g_offscreen_range;
    settings.skeleton_distance_m=g_bone_detail_distance;
    settings.fallback_height_m=g_pose_fallback?g_fallback_height:0.0f;
    settings.line_thickness=g_skeleton_thickness;
    settings.box_thickness=g_box_thickness;
    settings.radar_range_m=g_radar_range;
    settings.radar_dot_size=g_radar_dot_size;
    settings.marker_size=g_world_marker_size;
    settings.marker_thickness=g_world_marker_thickness;
    settings.marker_style=g_world_marker_style;
    settings.label_font=g_esp_font;
    settings.label_font_size=g_esp_font_size;
    settings.box_color=ImGui::ColorConvertFloat4ToU32(
        g_individual_esp_colors?g_esp_feature_colors[ESP_COLOR_BOX]:
        ImVec4(0.66f,0.34f,0.94f,1.0f));
    settings.skeleton_color=ImGui::ColorConvertFloat4ToU32(
        g_individual_esp_colors?g_esp_feature_colors[ESP_COLOR_SKELETON]:
        ImVec4(0.66f,0.34f,0.94f,1.0f));
    settings.label_color=ImGui::ColorConvertFloat4ToU32(
        g_individual_esp_colors?g_esp_feature_colors[ESP_COLOR_NAME]:
        ImVec4(0.96f,0.92f,1.0f,1.0f));
    settings.glow=g_glow;
    settings.glow_radius=g_glow_radius;
    settings.glow_opacity=g_glow_opacity;
    settings.glow_color=(g_glow_color_v.x!=0.0f||g_glow_color_v.y!=0.0f||
        g_glow_color_v.z!=0.0f)?
        ImGui::ColorConvertFloat4ToU32(g_glow_color_v):0;

    study2::Stats stats{};
    LARGE_INTEGER render_started{},render_finished{};
    QueryPerformanceCounter(&render_started);
    study2::Draw(draw_list,frame,settings,now_ms,&stats);
    QueryPerformanceCounter(&render_finished);
    const double render_cpu_ms=g_qpc_frequency>0&&
        render_finished.QuadPart>=render_started.QuadPart?
        (double)(render_finished.QuadPart-render_started.QuadPart)*1000.0/
            (double)g_qpc_frequency:0.0;
    g_boxes_drawn=stats.boxes_drawn;
    for(uint32_t i=0;i<actor_count&&g_first_projected.size()<4;i++) {
        ImVec2 point{};
        if(study2::Project(g_study2_camera,actors[i].root,point))
            g_first_projected.push_back(ProjectedRow{actors[i].identity,
                Vec3{actors[i].root.x,actors[i].root.y,actors[i].root.z},
                Projection{point.x,point.y,0.0f}});
    }
    static uint64_t last_render_log_ms=0;
    if(now_ms-last_render_log_ms>=2000) {
        const uint64_t camera_age=g_study2_camera.sampled_ms&&
            now_ms>=g_study2_camera.sampled_ms?
            now_ms-g_study2_camera.sampled_ms:UINT64_MAX;
        log_line("[STUDY2:ESP] draw_cpu_ms=%.3f camera_valid=%u camera_age_ms=%llu camera_held=%u actors=%u pose_joined=%u identity_misses=%u pose_valid=%u pose_age_max_ms=%llu pose_root_delta_max_m=%.3f head_anchors=%u seen=%u drawn=%u boxes=%u boxes_enabled=%u skeleton=%d skeleton_segments=%u markers=%u markers_drawn=%u no_bounds=%u stale_pose=%u rejected_projection=%u vehicle_pose_rejected=%u vehicle_marker_fallbacks=%u vehicles_without_root=%u accepted=%u skel_ok=%u null_model=%u zero_bones=%u stale_pose_skel=%u seated=%u dist_cull=%u class_reject=%u fallback_drawn=%u",
             render_cpu_ms,
             g_study2_camera.valid?1u:0u,
             (unsigned long long)camera_age,
             g_study2_camera.is_held?1u:0u,
             actor_count,
             pose_joined,pose_identity_misses,pose_valid_actors,
             (unsigned long long)pose_age_max_ms,pose_root_delta_max_m,
             head_anchors,
             stats.actors_seen,stats.actors_drawn,stats.boxes_drawn,
            g_boxes?1u:0u,g_skeleton_mode,stats.skeleton_segments,marker_count,
            stats.markers_drawn,stats.actors_rejected_bounds,
            stats.rejected_pose_stale,stats.rejected_projection,
            stats.vehicle_pose_rejected,stats.vehicle_marker_fallbacks,
            stats.vehicles_without_root,
            stats.skel_ok+stats.skel_stale_pose+stats.skel_null_model+
                stats.skel_zero_bones+stats.skel_seated+stats.skel_dist_cull+
                stats.skel_class_reject,
            stats.skel_ok,stats.skel_null_model,stats.skel_zero_bones,
            stats.skel_stale_pose,stats.skel_seated,stats.skel_dist_cull,
            stats.skel_class_reject,stats.skel_fallback_drawn);
        if(g_camera_snapshot.valid&&g_have_actor_state) {
            const Vec3 camera_delta=sub(g_camera_snapshot.position,
                g_actor_state.cam_pos);
            log_line("[PROJ:ALIGN] pos_delta=%.3f dot_fwd=%.3f dot_right=%.3f dot_up=%.3f matrix_screen=%lux%lu actor_screen=%lux%lu",
                norm(camera_delta),dot(g_camera_snapshot.forward,g_actor_state.cam_fwd),
                dot(g_camera_snapshot.right,g_actor_state.cam_right),
                dot(g_camera_snapshot.up,g_actor_state.cam_up),
                (unsigned long)g_study2_camera.width,
                (unsigned long)g_study2_camera.height,
                (unsigned long)g_actor_state.screen_w,
                (unsigned long)g_actor_state.screen_h);
        }
        for(uint32_t i=0;i<actor_count&&i<3;i++) {
            ImVec2 matrix_screen{};
            Projection basis_screen{};
            Vec3 root=Vec3{actors[i].root.x,actors[i].root.y,actors[i].root.z};
            const bool matrix_ok=study2::Project(g_study2_camera,
                actors[i].root,matrix_screen);
            const bool basis_ok=project(root,basis_screen);
            Vec3 top=root;
            top.y+=g_pose_fallback?g_fallback_height:1.75f;
            ImVec2 matrix_top{};
            const bool top_ok=study2::Project(g_study2_camera,
                study2::Vec3{top.x,top.y,top.z},matrix_top);
            log_line("[PROJ:ACTOR] index=%u addr=0x%llX world=(%.2f,%.2f,%.2f) dist=%.1f matrix=%s(%.1f,%.1f) basis=%s(%.1f,%.1f) top=%s(%.1f,%.1f) vehicle=%u pose=%u mask=0x%X",
                i,(unsigned long long)actors[i].identity,
                root.x,root.y,root.z,actors[i].distance_m,
                matrix_ok?"ok":"reject",matrix_screen.x,matrix_screen.y,
                basis_ok?"ok":"reject",basis_screen.x,basis_screen.y,
                top_ok?"ok":"reject",matrix_top.x,matrix_top.y,
                actors[i].in_vehicle?1u:0u,actors[i].pose.valid?1u:0u,
                actors[i].pose.valid_mask);
        }
        const uint32_t raw_loot=g_copy.loot_marker_count;
        const uint32_t rare_raw=g_copy.rare_item_count;
        log_line("[LOOT:COUNT] lists=12 raw=%u rare=%u frame_added=%u rendered=%u",
            raw_loot,rare_raw,marker_count,stats.markers_drawn);
        last_render_log_ms=now_ms;
    }
}

static void draw_camera_calibration_banner(ImDrawList *draw_list,
    float width,uint64_t now_ms)
{
    static uint64_t calibration_started_ms=0;
    static uint64_t invalid_since_ms=0;
    static uint64_t valid_since_ms=0;
    static bool banner_visible=false;
    static int previous_shown=-1,previous_reason=-1;
    const bool camera_validated=projection_gate_ready();
    if(camera_validated) {
        invalid_since_ms=0;
        if(banner_visible) {
            if(!valid_since_ms) valid_since_ms=now_ms;
            if(now_ms>=valid_since_ms&&now_ms-valid_since_ms>=500) {
                banner_visible=false;
                calibration_started_ms=0;
                valid_since_ms=0;
            }
        }
    } else {
        valid_since_ms=0;
        if(!invalid_since_ms) {
            invalid_since_ms=now_ms;
            calibration_started_ms=now_ms;
        }
        if(!banner_visible&&now_ms>=invalid_since_ms&&
            now_ms-invalid_since_ms>=300)
            banner_visible=true;
    }
    const int shown=banner_visible?1:0;
    if(shown) {
        const uint64_t elapsed=now_ms>=calibration_started_ms?
            now_ms-calibration_started_ms:0;
        const int reason=elapsed<8000?0:1;
        const char *text=reason==0?"CALIBRANDO CAMERA":
            "CAMERA NAO CALIBRADA";
        const ImVec2 size=ImGui::CalcTextSize(text);
        const ImVec2 pos(width-16.0f-size.x,16.0f);
        const ImU32 black=IM_COL32(0,0,0,255);
        for(int oy=-1;oy<=1;oy++) for(int ox=-1;ox<=1;ox++) {
            if(!ox&&!oy) draw_list->AddText(pos,
                IM_COL32(255,48,48,255),text);
            else draw_list->AddText(ImVec2(pos.x+(float)ox,
                pos.y+(float)oy),black,text);
        }
        if(previous_shown!=shown||previous_reason!=reason) {
            log_line("[CAM:BANNER] shown=y reason=%s elapsed_ms=%llu",
                reason==0?"calibrating":"invalid",
                (unsigned long long)elapsed);
            previous_shown=shown; previous_reason=reason;
        }
    } else {
        if(previous_shown!=shown||previous_reason!=2)
            log_line("[CAM:BANNER] shown=n reason=none elapsed_ms=0");
        previous_shown=0; previous_reason=2;
    }
}

void draw_overlay()
{
    g_boxes_drawn=0;
    g_first_projected.clear();
    ImDrawList *draw_list=ImGui::GetBackgroundDrawList();
    const float width=(float)g_width,height=(float)g_height;
    const float center_x=width*0.5f,center_y=height*0.5f;
    const uint64_t now_ms=GetTickCount64();
    draw_camera_calibration_banner(draw_list,width,now_ms);
    /* The strict legacy chain can remain pending while the independently
       validated live actor/camera stream is already rendering correctly. */
    static uint64_t pending_since_ms=0;
    const bool overlay_ready=live_overlay_data_ready();
    if(!overlay_ready) {
        if(!pending_since_ms) pending_since_ms=now_ms;
    } else {
        pending_since_ms=0;
    }
    if(!overlay_ready&&pending_since_ms&&now_ms>=pending_since_ms&&
        now_ms-pending_since_ms>=500) {
        const float x=18.0f,y=20.0f,w=std::min(560.0f,width-36.0f),h=44.0f;
        draw_list->AddRectFilled(ImVec2(x,y),ImVec2(x+w,y+h),
            IM_COL32(28,12,16,238),8.0f);
        draw_list->AddRect(ImVec2(x,y),ImVec2(x+w,y+h),
            IM_COL32(240,64,80,245),8.0f,0,1.5f);
        draw_list->AddText(ImVec2(x+14.0f,y+8.0f),
            IM_COL32(255,104,112,255),ui("CARREGANDO CHEAT","LOADING CHEAT"));
    }
    if(g_aim_enabled&&g_aim_show_fov)
        draw_list->AddCircle(ImVec2(center_x,center_y),std::max(10.0f,
            std::min(1000.0f,g_aim_fov_px)),IM_COL32(198,99,218,150),96,1.0f);
    draw_startup_popup(draw_list);
    if(g_have_actor_state&&g_esp_enabled) draw_study2_esp(draw_list,now_ms);
    /* §3: calibration banner — centered while camera is being re-resolved */
    /* FOV recalculation banner — shown while fov_stable=false but camera is live */
    if(g_show_local_view_angles&&g_have_actor_state&&g_gates.g1) {
        const Vec3 end=add(g_actor_state.cam_pos,
            scale(g_actor_state.cam_fwd,25.0f));
        Projection start_screen{},end_screen{};
        if(project(g_actor_state.cam_pos,start_screen)&&project(end,end_screen))
            draw_list->AddLine(ImVec2(start_screen.x,start_screen.y),
                ImVec2(end_screen.x,end_screen.y),
                IM_COL32(255,230,90,230),2.0f);
    }
    if(g_show_diagnostic_hud&&g_have_actor_state) {
        char status[128]={};
        _snprintf_s(status,sizeof(status),_TRUNCATE,
            "entities %u | boxes %u/%u | camera %s | FOV %.0f",
            g_actor_state.entity_count,g_boxes_drawn,
            g_boxes?1u:0u,
            g_study2_camera.valid?"Study2":"waiting",g_gates.fov);
        add_outlined_text(draw_list,ImVec2(18.0f,height-28.0f),
            IM_COL32(235,235,245,220),status);
    }
}
