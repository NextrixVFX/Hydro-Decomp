#pragma once
#include <array>
#include <cstdio>

#include <workspace/core/assets/archive.hxx>
#include <workspace/core/assets/model.hxx>
#include <workspace/core/assets/skin.hxx>
#include <workspace/core/entity/bind.hxx>
#include <workspace/core/entity/schema.hxx>
#include <workspace/core/ui/overlay.hxx>
#include <workspace/core/light/rig.hxx>
#include <workspace/core/trigger/set.hxx>
#include <workspace/core/assets/reader.hxx>
#include <workspace/core/assets/tree.hxx>
#include <workspace/core/game/boxes.hxx>
#include <workspace/core/game/input.hxx>
#include <workspace/core/game/identity.hxx>
#include <workspace/core/game/language.hxx>
#include <workspace/core/game/docked.hxx>
#include <workspace/core/world/control.hxx>
#include <workspace/core/world/effects.hxx>
#include <workspace/core/world/pfx.hxx>
#include <workspace/core/entity/light.hxx>
#include <workspace/core/entity/node.hxx>
#include <workspace/core/game/types.hxx>
#include <workspace/core/world/kernel.hxx>
#include <workspace/core/world/grid.hxx>
#include <workspace/core/world/livery.hxx>
#include <workspace/core/world/race.hxx>
#include <workspace/core/world/strings.hxx>
#include <workspace/core/world/session.hxx>
#include <workspace/core/world/joints.hxx>
#include <workspace/core/world/playback.hxx>
#include <workspace/core/world/latch.hxx>
#include <workspace/core/world/build.hxx>
#include <workspace/core/world/drive.hxx>
#include <workspace/core/world/water.hxx>
#include <workspace/core/world/watchers.hxx>
#include <workspace/core/world/background.hxx>
#include <workspace/core/world/action.hxx>
#include <workspace/core/world/settings.hxx>
#include <workspace/core/world/sorted.hxx>
#include <workspace/core/world/hudpass.hxx>
#include <workspace/core/world/mode.hxx>
#include <workspace/core/world/foliage.hxx>
#include <workspace/core/audio/vuaudio.hxx>
#include <workspace/core/assets/texture.hxx>
#include <workspace/utility/logger.hxx>
#include <workspace/utility/trace.hxx>
#include <workspace/utility/math.hxx>

#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <map>
#include <deque>
#include <set>
#include <string>
#include <utility>
#include <vector>

#if defined( _WIN32 )
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <Windows.h>
#endif

// Screens/Background. Static models keep the transforms from their
// VuTransformComponent, and the front-end camera is the one stored on
// VuSetFrontEndCameraEntity.
#include <workspace/core/world/stage.hxx>
#include <workspace/core/world/waterpass.hxx>

#include <workspace/core/world/benchrun.hxx>

class c_world
{
public:
    c_world( )
    {
        gfx_record_default( m_gfx_record );
        m_eye[ 0 ] = 0.0f;
        m_eye[ 1 ] = -40.0f;
        m_eye[ 2 ] = 18.0f;
        m_target[ 0 ] = 0.0f;
        m_target[ 1 ] = 0.0f;
        m_target[ 2 ] = 4.0f;
    }

    const float* eye( ) const { return m_eye; }
    const float* target( ) const { return m_target; }
    float far_plane( ) const { return m_far; }

private:
    // A VuRotateMotionEntity (world/rotate.hxx): slot 6 0x61A420 finds the "Entity" ref's motion component and, with "Initially
    // Active", runs "Activate" 0x61A4F0; the "Motion" tick 0x61A6E0 runs slot 14 while active.
    struct rotator_t
    {
        std::string path;
        entity_t* entity = nullptr;
        entity_t* target = nullptr;              // the ref's entity
        c_joints::motion_t* motion = nullptr;    // +0x68
        rotate_motion_t value;
        bool initially_active = false, one_shot = false;
        bool active = false, latch = false;      // +0x6C / +0x6D
    };

    struct cached_part_t
    {
        int geometry = -1;
        int texture = -1;
        int detail = -1;
        int index_start = 0;
        int index_count = 0;
        int alpha_test = 0;
        int shader = -1;   // the part's material (model_part_t::shader) - a skin's index
        int layer = -1;    // model_part_t's type, shading, DiffuseAlpha and aabb
        int shading = 0;
        float diffuse_alpha = 1.0f;
        bool has_box = false;
        float box[ 8 ]{};
        float node[ 16 ]{};
        // The authored shading constants, carried from the model's material
        // table through to c_engine::shade(). The cube is kept as a NAME and
        // resolved at place time, not here: the model cache is filled during
        // the entity walk, and a model loaded before the scene's
        // VuSubstituteAssetEntity is visited would resolve Proxy_cube to the
        // placeholder asset - which really exists in the pack, so the wrong
        // answer would succeed silently instead of erroring.
        std::string cube;
        float specular[ 3 ]{ 1.0f, 1.0f, 1.0f };
        // The material's DiffuseColor. The retail pixel shader folds it into
        // the lit term, so it tints every material, not just reflective ones.
        float diffuse[ 3 ]{ 1.0f, 1.0f, 1.0f };
        float specular_amount = 0.0f;
        float environment_amount = 0.0f;
    };

    // pack_path: models.hxx
    std::string pack_path( ) const;

    // texture_for: models.hxx
    int texture_for( const std::string& path );
    void prewarm( const std::string& project );   // world/prewarm.hxx
    void prewarm_report( double start ) const;
    // Ours: the load's window ends with the first frame's overlay. That frame reads the HUD and the debris, and frees the cache, before anything is shown.
    void load_close( )
    {
        if ( m_load_settle == 0 || --m_load_settle != 0 )
            return;
        m_archive.cache_end( );
        m_archive.watch_late( m_load_race );
        prewarm_report( m_load_start );
    }

    // cube_for: models.hxx
    int cube_for( const std::string& path );

    // The drawable parts of a geom pattern's model, in the small form c_pfx
    // asks for. A VuPfxGeomPattern draws a static model per particle, and the
    // model cache lives here, so the pfx system gets it through the same kind
    // of callback it already uses for texture ids.
    struct pfx_part_t
    {
        int geometry = -1;
        int texture = -1;
        int detail = -1;
        int index_start = 0;
        int index_count = 0;
        float node[ 16 ]{};
    };

    // pfx_parts: models.hxx
    const std::vector< pfx_part_t >& pfx_parts( const std::string& asset );

    // model_for: models.hxx
    const std::vector< cached_part_t >& model_for( const std::string& asset );

    void foliage_build( const entity_t& root );

    const value_t* template_root( const std::string& name )
    {
        auto existing = m_templates.find( name );
        if ( existing == m_templates.end( ) )
        {
            std::vector< std::uint8_t > bytes;
            value_t parsed{};
            const std::string path = "VuTemplateAsset/" + name;
            if ( m_archive.read( path.c_str( ), bytes ) )
                parsed = c_reader( bytes ).parse( );
            else
                LOG_ERROR( "template %s", path.c_str( ) );
            existing = m_templates.emplace( name, std::move( parsed ) ).first;
        }

        const value_t* project = find( existing->second, "VuProject" );
        return project != nullptr ? find( *project, "RootEntity" ) : nullptr;
    }

    // Every property key a level actually authors, per entity class. This is
    // the input side of the silent-drop audit: what the data offers. What the
    // code consumes is the other side, and the gap between them is the list of
    // authored values this engine currently throws away.
    void record_authored( const std::string& type, const value_t* block )
    {
        if ( block == nullptr || block->kind != value_t::kind_t::object )
            return;
        std::set< std::string >& keys = m_authored_keys[ type ];
        for ( const auto& pair : block->object )
            keys.insert( pair.first );
    }

    // Report it against the retail schema. A key the schema does not declare
    // means the schema is incomplete for that class - the emulator could not
    // finish its constructor, or the class is not in the table at all - and
    // that is worth knowing before anything is built on top of it.
    void audit_authored( ) const
    {
        int classes_known = 0;
        int classes_unknown = 0;
        int keys_declared = 0;
        int keys_undeclared = 0;
        for ( const auto& pair : m_authored_keys )
        {
            const entity_schema_t* schema = entity_schema_find( pair.first.c_str( ) );
            if ( schema == nullptr )
            {
                ++classes_unknown;
                LOG_VERBOSE( "authored: %-34s %2u keys, NO SCHEMA",
                    pair.first.c_str( ), static_cast< unsigned >( pair.second.size( ) ) );
                continue;
            }
            ++classes_known;
            std::string missing;
            for ( const std::string& key : pair.second )
            {
                if ( entity_schema_property( schema, key.c_str( ) ) != nullptr )
                {
                    ++keys_declared;
                    continue;
                }
                ++keys_undeclared;
                missing += ( missing.empty( ) ? "" : ", " ) + key;
            }
            if ( !missing.empty( ) )
            {
                LOG_VERBOSE( "authored: %-34s declares %d, NOT in schema: %s",
                    pair.first.c_str( ), schema->m_count, missing.c_str( ) );
            }
        }
        LOG_INFO( "authored keys: %d classes with a schema, %d without; %d keys declared, %d not",
            classes_known, classes_unknown, keys_declared, keys_undeclared );
    }

    // VuSetFrontEndCameraEntity, read from its constructor @0x408b00 and its
    // one input plug's handler @0x408f90. All seven properties and all four
    // defaults are the constructor's own: Interpolation Time 0x40000000 = 2.0
    // at +0x60, the three Modify booleans FALSE at +0x64/+0x65/+0x66, Eye and
    // Target Position zero at +0x68/+0x78, Far Plane 0x447A0000 = 1000 at
    // +0x88.
    //
    // THE ENTITY DOES NOTHING AT LOAD. @0x408f90 is the whole of its
    // behaviour, and it runs only when the "Trigger" input plug fires.
    //
    // The members are VuSetFrontEndCameraEntity's loaded targets (engine
    // entity/actions.hxx, from the retail tree).
    struct front_end_camera_t
    {
        float interpolation_time = 0.0f;
        bool modify_eye = false;
        bool modify_target = false;
        bool modify_far = false;
        float eye[ 3 ]{};
        float target[ 3 ]{};
        float far_plane = 0.0f;
    };

    // The remaining front-end camera path - the screen-to-screen blend - was
    // inferred and is banked in reference/shot.hxx.

    // A type that starts with '#' is a VuTemplateAsset. The instance transform
    // and properties replace the template root; the template supplies the entity.
    // `trail` is the entity's absolute path, built from the "name" field that
    // sits BESIDE "type" and "data" rather than inside the Properties. The
    // event graph addresses entities by exactly this path - a
    // VuPlayAnimationEntity names its target as, for instance,
    // "Hydroelectric/Terrain/zone06 folder/Props/Helicopter stuff/Helicopter"
    // - so the path has to be carried down the walk to resolve any of it.
    void visit( const value_t& entity, const float* parent, bool use_local = true,
        const value_t* overlay = nullptr, const std::string& trail = std::string( ) )
    {
        const value_t* data = find( entity, "data" );
        const value_t* label = find( entity, "name" );
        const std::string here = label != nullptr && label->kind == value_t::kind_t::text
            && !label->text.empty( )
            ? ( trail.empty( ) ? label->text : trail + "/" + label->text )
            : trail;
        // A TEMPLATE INSTANCE OVERRIDES ITS CHILDREN BY NAME. The instance
        // node's "ChildEntities" is an OBJECT keyed by child name - not the
        // LIST an ordinary entity carries - and each entry holds "Components"
        // and "Properties" DIRECTLY, with no "data" wrapper. The template
        // definition supplies the structure; the instance supplies the
        // placement. Measured on the WarningSiren templates, whose thirteen
        // instances carry the only transform in the whole subtree.
        const value_t* override_node = m_pending_override;
        m_pending_override = nullptr;
        const value_t* over_components = override_node != nullptr
            ? find( *override_node, "Components" ) : nullptr;
        if ( override_node != nullptr )
        {
            ++m_overrides_seen;
            if ( over_components != nullptr && find( *over_components, "VuTransformComponent" ) != nullptr )
                ++m_overrides_placed;
            // Every component key an override carries that is NOT the
            // transform. The transform is merged; anything else here is read
            // from the TEMPLATE's copy, so this census is the measure of what
            // that costs.
            if ( over_components != nullptr )
                for ( const auto& pair : over_components->object )
                    if ( pair.first != "VuTransformComponent" )
                        ++m_override_components[ pair.first ];
        }
        if ( override_node != nullptr && overlay == nullptr )
        {
            const value_t* over_properties = find( *override_node, "Properties" );
            if ( over_properties != nullptr )
                overlay = over_properties;
        }

        const value_t* components = data != nullptr ? find( *data, "Components" ) : nullptr;
        float local[ 16 ]{};
        math_identity( local );
        if ( use_local )
        {
            // The instance's own transform wins over the template's.
            const value_t* transform = over_components != nullptr
                ? find( *over_components, "VuTransformComponent" ) : nullptr;
            if ( transform == nullptr && components != nullptr )
                transform = find( *components, "VuTransformComponent" );
            const value_t* properties = transform != nullptr ? find( *transform, "Properties" ) : nullptr;
            if ( properties != nullptr && properties->kind == value_t::kind_t::object && !properties->object.empty( ) )
                read_transform( *properties, local );
        }
        float world[ 16 ]{};
        math_multiply( world, parent, local );

        // Every entity's placed transform, by path. An attach composes the
        // child onto its PARENT ENTITY, not onto a placement, and the parent
        // is named by a ref that may resolve to an entity this walk has not
        // reached yet - so the matrix has to be recorded as it is computed.
        if ( !here.empty( ) )
        {
            std::array< float, 16 > placed{};
            std::memcpy( placed.data( ), world, sizeof( world ) );
            m_entity_world[ here ] = placed;
        }

        // The script connections and refs come from the retail tree
        // (load_entity_tree; engine entity/script.hxx).

        const value_t* type = find( entity, "type" );
        if ( type != nullptr && type->kind == value_t::kind_t::text && type->text.size( ) > 1 && type->text[ 0 ] == '#' )
        {
            const std::string name = type->text.substr( 1 );
            if ( m_stack.insert( name ).second )
            {
                const value_t* root = template_root( name );
                const value_t* properties = data != nullptr ? find( *data, "Properties" ) : nullptr;
                if ( root != nullptr )
                {
                    float carried[ 16 ];
                    std::memcpy( carried, world, sizeof( carried ) );
                    const float sx = std::sqrt( local[ 0 ] * local[ 0 ] + local[ 1 ] * local[ 1 ] + local[ 2 ] * local[ 2 ] );
                    const float sy = std::sqrt( local[ 4 ] * local[ 4 ] + local[ 5 ] * local[ 5 ] + local[ 6 ] * local[ 6 ] );
                    const float sz = std::sqrt( local[ 8 ] * local[ 8 ] + local[ 9 ] * local[ 9 ] + local[ 10 ] * local[ 10 ] );
                    const value_t* root_type = find( *root, "type" );
                    const bool foliage = root_type != nullptr && root_type->kind == value_t::kind_t::text && root_type->text == "VuFoliageEntity";
                    if ( foliage && sx > 0.95f && sx < 1.05f && sy > 0.95f && sy < 1.05f && sz > 0.95f && sz < 1.05f )
                    {
                        const value_t* root_data = find( *root, "data" );
                        const value_t* root_components = root_data != nullptr ? find( *root_data, "Components" ) : nullptr;
                        const value_t* root_transform = root_components != nullptr ? find( *root_components, "VuTransformComponent" ) : nullptr;
                        const value_t* root_properties = root_transform != nullptr ? find( *root_transform, "Properties" ) : nullptr;
                        if ( root_properties != nullptr )
                        {
                            float tmpl[ 16 ];
                            math_identity( tmpl );
                            read_transform( *root_properties, tmpl );
                            math_multiply( carried, world, tmpl );
                        }
                    }
                    // A template's root must not add a segment of its own, or
                    // every path beneath it gains a level the event graph's
                    // EntityName does not have.
                    //
                    // The instance's per-child overrides ride down with it.
                    // They key the template root's OWN children by name, one
                    // level only, so a nested template instance replaces the
                    // map rather than inheriting it - saved and restored here.
                    const value_t* saved_overrides = m_child_overrides;
                    const value_t* instance_children = data != nullptr
                        ? find( *data, "ChildEntities" ) : nullptr;
                    m_child_overrides = instance_children != nullptr
                        && instance_children->kind == value_t::kind_t::object
                        ? instance_children : nullptr;
                    visit( *root, carried, false, properties, here );
                    m_child_overrides = saved_overrides;
                }
                m_stack.erase( name );
                if ( root != nullptr )
                    return;
            }
        }

        if ( type != nullptr && type->kind == value_t::kind_t::text && data != nullptr )
        {
            const value_t* properties = find( *data, "Properties" );
            record_authored( type->text, properties );
            record_authored( type->text, overlay );
            // VuSetFrontEndCameraEntity is built from the retail entity tree (load_entity_tree).
            // VuWaterSurfaceEntity is handled by the water work in its own
            // right - it has 14 authored properties and none of the geometry,
            // height resolution or displacement that read them has been
            // transliterated. The partial reader that used to sit here, and
            // the rectangle-overlap height lookup it fed, are banked in
            // reference/water.hxx.
            // VuWaterTextureSettingsEntity feeds the ocean from the retail entity
            // tree (load_entity_tree).
            if ( ( type->text == "VuInfiniteOceanWaveEntity" || type->text == "VuRectangularOceanWaveEntity" ) && properties != nullptr )
            {
                const bool rectangular = type->text == "VuRectangularOceanWaveEntity";
                const float center[ 2 ] = { world[ 12 ], world[ 13 ] };
                const float extent[ 2 ] = {
                    std::sqrt( world[ 0 ] * world[ 0 ] + world[ 1 ] * world[ 1 ] + world[ 2 ] * world[ 2 ] ),
                    std::sqrt( world[ 4 ] * world[ 4 ] + world[ 5 ] * world[ 5 ] + world[ 6 ] * world[ 6 ] )
                };
                // Every key, unit and default below comes from the schema -
                // VuInfiniteOceanWaveEntity_ctor @0x5d8380 and
                // VuRectangularOceanWaveEntity_ctor @0x5d8ad0, both emulated.
                // Wave Direction is a VuAngleProperty and the two Decay Ratios
                // are VuPercentageProperty, so the binder converts an authored
                // value and leaves a constructor default alone, which is
                // already stored.
                const c_entity_binder bind( type->text, overlay, properties );
            }
            // VuPointWaveEntity comes from the retail tree (load_entity_tree: m_point_waves).
            // VuGlobalGfxSettingsEntity feeds the fog and the far plane from the
            // retail entity tree (load_entity_tree).
            // VuFoliageEntity drew a hand-built billboard quad from an invented
            // vertex layout. Deleted; build it from the entity's own draw path.
            // VuStaticPfxEntity is built from the retail entity tree (load_entity_tree).
            // VuSkyBoxEntity is read from the retail entity tree (load_entity_tree).
            // VuAmbientLightEntity / VuDirectionalLightEntity feed the rig from the
            // retail entity tree (load_entity_tree).
            // VuSubstituteAssetEntity (Proxy_cube -> Hydro/Outside on Hydroelectric) is its game-start Trigger 0x5F4BD0 on the
            // loaded entity (graph.hxx), no longer a load-time read here.
            // VuTriggerPlaneEntity / VuTriggerBoxEntity, VuOneShotFilterEntity, VuDelayEntity,
            // VuGenericEventEntity, VuOnProjectInitializedEntity, VuIfEntity, VuAttachEntity,
            // VuBooleanEntity, VuCoronaEntity, VuRotateMotionEntity and VuPlayAnimationEntity
            // (its properties AND its plugs' links), the per-class census and the class
            // behind each path come from the retail entity tree (load_entity_tree; engine
            // entity/actions.hxx, entity/script.hxx).
        }

        // The model-draw components (Vu3dDrawStaticModelComponent, Vu3dDrawAnimatedModelComponent) are placed
        // from the retail entity tree (load_entity_tree).

        const value_t* children = data != nullptr ? find( *data, "ChildEntities" ) : nullptr;
        if ( children != nullptr && children->kind == value_t::kind_t::list )
        {
            for ( const value_t& child : children->list )
            {
                // Hand this child its instance override, if the template
                // instance above named one, and take the map out of scope for
                // the child's own subtree - the override map is one level
                // deep, keyed by the template root's direct child names.
                const value_t* child_name = find( child, "name" );
                const value_t* saved_overrides = m_child_overrides;
                m_pending_override = m_child_overrides != nullptr && child_name != nullptr
                    && child_name->kind == value_t::kind_t::text
                    ? find( *m_child_overrides, child_name->text.c_str( ) ) : nullptr;
                m_child_overrides = nullptr;
                visit( child, world, true, nullptr, here );
                m_child_overrides = saved_overrides;
            }
        }

    }




    // ref_target: motion.hxx
    std::string ref_target( const std::string& owner, const std::string& name ) const;

    // generic_event: graph.hxx
    void generic_event( const std::string& name, int depth );

    // update_rotators: motion.hxx
    void update_rotators( float dt );

    // motion_child / motions_game_initialize / rotator_activate / rotator_deactivate: motion.hxx
    void motion_unread( const entity_t& child );
    void motion_child( entity_t& child, const float* matrix, const float* linear, const float* angular );
    void motions_game_initialize( );
    void rotator_activate( rotator_t& motion );
    void rotator_deactivate( rotator_t& motion );
    skel_instance_t* prop_instance( entity_t& e );
    void animated_attach_tick( );
    bool motion_release( const entity_t& e );



    // One end of an event-graph link: the other plug's owner (its path) and name.
    // Every plug's links are held, inputs' as well as outputs' - as retail's +0x50
    // lists are - and only outputs are fired; the ctor-declared direction is in
    // the tree (engine entity/script.hxx).
    // Declared up here because fire() and the graph maps use it.
    struct edge_t
    {
        std::string entity;
        std::string plug;
    };

    // A VuRetVal - what a plug handler returns. Retail's is a type tag plus a
    // union; the only tag we have seen produced is 3, which
    // VuBoolean_onGet @0x5e57f0 writes along with the bool, and which
    // VuIfEntity_onTriggerPlug @0x5dde60 checks for before it branches. The
    // tag is carried rather than assumed so a later type cannot be silently
    // read as a bool. Declared here because fire() and dispatch() return it.
    struct retval_t
    {
        int type = 0;
        bool value = false;
        // The whole value word (type 1 an int, 3 a bool in its low byte) and,
        // for type 4, the char* - what the logic entities (world/logic.hxx)
        // answer and read back.
        std::uint32_t word = 0;
        const char* text = nullptr;
    };


    // plug_returns_value: graph.hxx
    static bool plug_returns_value( const std::string& type, const std::string& plug );

    // fire: graph.hxx
    // `params`: the VuParams the output packs (0x80 data bytes, +0x80 the size; null = none), handed to every link.
    retval_t fire( const std::string& owner, const std::string& plug, int depth = 0, const std::uint8_t* params = nullptr );

    // dispatch: graph.hxx
    retval_t dispatch( const std::string& entity, const std::string& plug, int depth = 0, const std::uint8_t* params = nullptr );

    // project_initialized / race_triggers: graph.hxx
    void project_initialized( );
    void race_triggers( );

    // set_boolean: graph.hxx
    retval_t set_boolean( const std::string& entity, bool value, int depth );

    // update_delays: graph.hxx
    void update_delays( float dt );
    // Ours, the Benchmark mode (world/benchmark.hxx).
    benchmark_t m_benchmark;
    void benchmark_start( );
    void benchmark_track( );
    void benchmark_next_data( );
    void benchmark_enter( );
    void benchmark_frame( );
    void benchmark_after_exit( );
    ui_game_env_t menu_game_env( );

    // VuStringDBImpl's init (slot 5 0x53B700), once: the languages = the factory's getAssetNames("VuStringAsset")
    // (the pack's names; only their membership is read), then setLanguage (slot 11 0x53B9C0) with the PLATFORM's
    // language (g_vumetrosys vt+0x48: --language, else system_language 0x4EBFE0 on the system's tag, game/language.hxx;
    // the dev config's override is compiled out of retail). The asset: the pack's VuStringAsset/<language> through VuDBAsset's read 0x5C1270.
    void string_db_ready( )
    {
        if ( m_string_db_ready )
            return;
        m_string_db_ready = true;
        for ( const std::string& n : m_archive.names( "VuStringAsset/" ) )
            m_string_db.languages.push_back( n );
        const char* lang = c_engine::option( "language" );
        std::string language = k_language_default;
        if ( lang )
            language = lang;
        else
            system_language( platform_language_tag( ), language );
        const bool ok = string_db_set_language( m_string_db, language, [ this ]( const std::string& l ) -> const value_t* {
            std::vector< std::uint8_t > blob;
            if ( !m_archive.read( ( "VuStringAsset/" + l ).c_str( ), blob ) || !pfx_asset_document( blob, m_string_asset ) )
                return nullptr;
            return &m_string_asset;
        } );
        LOG_INFO( "VuStringDB: language %s (the platform's answer: %s), %u strings%s", m_string_db.language.c_str( ), lang ? "--language" : "the system's tag",
                  static_cast< unsigned >( m_string_db.strings.size( ) ), ok ? "" : " - the asset did not load (UNKNOWN)" );
        m_string_db.strings[ string_db_hash( "Benchmark" ) ] = "Benchmark";   // ours: world/benchmark.hxx
        m_string_db.strings[ string_db_hash( "Benchmark_Info" ) ] = "Every level in turn, driven by the AI at double speed.";
    }

    // The race HUD projects and their countdown (world/huds.hxx).
    void load_huds( const char* const* names = k_race_hud_projects );
    void bind_game_screens( );   // huds.hxx: Results' VuCommonScreen into s.rules.screen_hooks
    void hud( int project, race_hud_verb_t verb, float dt );
    void ui_frame( );
public:
    ~c_world( )   // 0x4DAA28
    {
        m_pause_menu.reset( );   // its dtor 0x4BB330 calls back into m_race / m_audio, destroyed before it otherwise
        saves_exit( );
    }

private:
    // The saves (world/saves.hxx).
    void saves_exit( );
    void saves_start( );
    void saves_profile_listeners( );
    void saves_commit( );
    void saves_game( );
    void saves_input( platform_input_t& in );
    void saves_bind( );
    bool m_saves_started = false;
    bool m_saves_on = false;
    c_profile_manager m_profile;                        // g 0x759084
    c_cloud_save m_cloud;                               // g 0x758FA0
    value_t m_hidden_db;                                // VuHiddenPackageManagerImpl +4's document
    c_hidden_packages m_hidden;                         // g 0x758FD0
    settings_t m_settings;                              // g 0x758FE0
    ui_settings_platform_t m_settings_platform;
    settings_hooks_t m_settings_hooks;
    cloud_profile_t m_cloud_profile;                    // g 0x7590FC's profile half
    c_unlock_manager m_unlock;                          // g 0x758FE8
    value_t m_unlock_db;
    value_t m_champ_db;
    ui_champ_env_t m_champ_env;
    void settings_start( );
    void water_fidelity( );
    void unlock_bind( );
    // VuActionGameMode +0x60 past its gate (ui/paused.hxx, world/huds.hxx pause_bind).
    void pause_bind( );
    std::unique_ptr< c_ui_pause_menu > m_pause_menu;
    ui_touch_device_t m_touch;                          // g 0x759070: its callback list; no touches reach it (a hook)
    std::unique_ptr< entity_t > m_pause_root;
    std::unique_ptr< c_ui_binding > m_pause_binding;
    // The game modes (world/mode.hxx, menu.hxx).
    friend class c_menu_mode;
    friend class c_title_mode;
    bool m_title = false;
    void menu_bind( );
    const value_t& title_db( );
    void title_enter( );
    void title_exit( );
    void title_sound( );
    void title_progress( int project, float value );
    bool title_launch( ) const;
    front_end_engine_t& title_engine( ) { return m_menu_engine; }
    friend class c_action_slot;
    void modes_bind( );
    void action_enter( );
    void action_exit( );
    void menu_enter( );
    void menu_exit( );
    const std::string& menu_tick( float dt );
    void menu_any_key( );
    std::uint32_t m_menu_pad = 0;
    ui_bind_hooks_t menu_hooks( int id );
    struct screen_state_t   // world/external.hxx: what a screen's entities hold outside the UI's tree
    {
        std::map< const entity_t*, sound_event_t > sounds;     // VuAudioEventEntity +0x78
        std::map< const entity_t*, logic_entity_t > logic;
        std::map< const entity_t*, msgbox_entity_t > boxes;    // VuMessageBoxEntity (world/msgbox.hxx)
    };
    screen_state_t m_game_screen_state;                 // the Results and Award projects
    screen_state_t m_pause_screen_state;                // the pause menu's project: goes with it (0x4BBC20)
    c_ui_binding* m_logic_binding = nullptr;            // the screen a logic handler runs on
    // The message boxes, world/msgbox.hxx: g 0x758FD4 and its project.
    c_msgbox_manager m_boxes;
    msgbox_screen_t m_box_screen;
    ui_message_box_t m_box_view;
    std::unique_ptr< entity_t > m_box_root;
    std::unique_ptr< c_ui_binding > m_box_binding;
    screen_state_t m_box_state;
    std::uint32_t m_box_image = 0u;
    bool m_boxes_tried = false;
    bool m_boxes_ready = false;
    platform_input_t* boxes_input( );
    bool m_pad_box = false;                             // g 0x758FC0 +0x1C
    void boxes_pad( bool connected, int pad );
    void boxes_start( );
    void boxes_tick( float dt );
    void boxes_draw( );
    void fade_draw( );
    void ghost_labels( );
    msgbox_ref_t boxes_show( const std::string& heading, const std::string& body, const std::string& text_a, const std::string& text_b = std::string( ) );
    void boxes_release( screen_state_t& state );
    void screen_state_release( screen_state_t& state );
    bool boxes_entity( screen_state_t& state, c_ui_binding& binding, entity_t& e, const char* plug );
    std::unique_ptr< entity_t > menu_load_root( const std::string& name );
    struct menu_project_t
    {
        std::unique_ptr< entity_t > root;
        std::unique_ptr< c_ui_binding > binding;
        screen_state_t state;
        gfx_static_model_t trophy{ };        // VuGameConfigEntity +0x304 (world/dock.hxx)
        float trophy_matrix[ 16 ] = { };
        const bool* trophy_shown = nullptr;  // its +0x324 while its draw object is added
    };
    // World/external.hxx.
    ui_profile_t menu_profile( );
    const logic_services_t& logic_services( );
    void logic_broadcast_event( const char* event, const ui_params_t& p );
    logic_entity_t* screen_logic( screen_state_t& state, entity_t& e );
    ui_ret_t screen_external( screen_state_t& state, c_ui_binding& binding, entity_t& e, const char* plug, const ui_params_t& p );
    void award_busy( const ui_params_t& p );
    bool menu_poster( std::uint32_t hash, const ui_params_t& p );
    void ui_play( const char* name )
    {
        std::uint32_t event = 0;
        if ( m_sound.get_event && m_sound.get_event( m_sound.user, name, 1u, &event, nullptr ) == 0 && m_sound.start )
            m_sound.start( m_sound.user, event );
    }
    // 0x4D2DE0 (g_vugameutil): DevConfig "MusicMute" (a dev switch: never set here) or a playing music channel ->
    // nothing. Else ConstantDB's MusicList (an array, non-empty); the gameutil root's Music/Order: absent (tag 0) ->
    // filled with the shuffle 0x50FF40 of 0..n-1 on VuRandom 0x736810 (each element cleared, then int) and Music/Index
    // read as is; present -> Index = (asInt(Index) + 1) % n written. The track = asInt(Order[Index]) (0x4FBC60 grows
    // the array), its entry when 0 <= track < n (else an empty container), AudioEvent, Volume -> +0x48 =
    // (float)pow( 10.0, Volume x 0.05f ); 0x564510 loads it and, on success, 0x564760 plays it and Channel::setVolume.
    void music_cue( )
    {
        audio_init( );
        if ( m_audio.music_playing( ) )
            return;
        if ( m_constant_db.tag == 0 )
        {
            std::vector< std::uint8_t > bytes;
            if ( m_archive.read( "VuDBAsset/ConstantDB", bytes ) )
                m_constant_db = c_reader( bytes ).parse( );
        }
        const value_t& list = member( member( m_constant_db, "VuDBAsset" ), "MusicList" );
        if ( list.tag != 5 || list.list.empty( ) )
            return;
        const int n = static_cast< int >( list.list.size( ) );
        json_member( json_member( m_game_util, "Music" ), "Order" );
        json_member( json_member( m_game_util, "Music" ), "Index" );
        value_t& music = json_member( m_game_util, "Music" );
        value_t& order = json_member( music, "Order" );
        value_t& index = json_member( music, "Index" );
        const auto as_int = []( const value_t& v ) -> int {   // 0x4FC450
            if ( v.tag == 1 ) return v.integer;
            if ( v.tag == 2 ) return static_cast< int >( v.real );
            if ( v.tag == 7 ) return static_cast< int >( json_lo( v ) );
            return 0;
        };
        const auto element = []( value_t& a, int i ) -> value_t& {   // 0x4FBC60
            if ( a.tag != 5 ) { json_clear( a ); a.tag = 5; a.kind = value_t::kind_t::list; }
            if ( i >= static_cast< int >( a.list.size( ) ) ) a.list.resize( static_cast< std::size_t >( i ) + 1 );
            return a.list[ static_cast< std::size_t >( i ) ];
        };
        int at;
        if ( order.tag == 0 )
        {
            std::vector< int > shuffled( static_cast< std::size_t >( n ) );
            ui_shuffle( m_vurandom, n, shuffled.data( ) );
            for ( int i = 0; i < n; ++i )
                json_set_int( element( order, i ), shuffled[ static_cast< std::size_t >( i ) ] );
            at = as_int( index );
        }
        else
        {
            at = ( as_int( index ) + 1 ) % n;
            json_set_int( index, at );
        }
        const int track = as_int( element( order, at ) );
        static const value_t empty{ };
        const value_t& entry = track >= 0 && track < n ? list.list[ static_cast< std::size_t >( track ) ] : empty;
        const value_t& event = member( entry, "AudioEvent" );
        const std::string name = event.tag == 4 ? event.text : std::string( );
        const float level = static_cast< float >( std::pow( 10.0, static_cast< double >( json_as_float( member( entry, "Volume" ) ) * 0.05f ) ) );
        m_audio.music_volume = level;
        if ( m_audio.music_load( name ) )
        {
            m_audio.music_play( );
            m_audio.music_set_volume( level );
            LOG_INFO( "audio: music '%s' (MusicList %d, %.3f)", name.c_str( ), track, level );
        }
    }
    logic_services_t m_logic_services;
    value_t m_profile_temp;                             // g 0x759084 +0x18
    value_t m_option_db;                                // gameutil +0x34
    msgbox_ref_t m_remap_box;                           // the remapping row's box (0x461940)
    value_t m_page_db;                                  // VuDBAsset/PageLayoutDB
    std::string m_logic_sku;                            // m_logic_game.sku: the pack's
    float m_menu_dt = 0.0f;                             // the tick manager's delta the screen tick sees
    ui_difficulty_env_t m_difficulty_env;
    mode_manager_t m_modes;
    front_end_engine_t m_menu_engine;
    std::unique_ptr< c_front_end > m_menu;
    std::map< int, menu_project_t > m_menu_projects;
    int m_menu_serial = 0;
    int m_menu_frames = 0;
    value_t m_menu_util;                                // gameutil +0x50 across the modes
    value_t m_menu_input_db;
    std::shared_ptr< platform_input_t > m_menu_input;
    value_t m_chosen;                                   // the GameData of the mode change
    bool m_has_chosen = false;
    void race_broadcast( const char* name, const ui_params_t* params = nullptr, int origin = -1 );
    void race_broadcast_hash( std::uint32_t hash, const char* name, const ui_params_t& p, int origin );
    void hud_post( std::uint32_t hash, const ui_params_t& p, int origin );
    bool m_hud_posting = false;
    static void multi_delay_ticked( void* user, float dt );

    // --front-end-defaults: the test profile through the recreated selector chain (world/front.hxx).
    std::unique_ptr< entity_t > front_end_screen( const std::string& name );
    static const entity_t* front_end_find( const entity_t& e, const char* type );
    bool front_end_defaults( const std::string& mode, const std::string& track, const std::string& course, const race_session_dbs_t& dbs,
                             value_t& game_data );

    // count_unhandled: graph.hxx
    void count_unhandled( const std::string& entity, const std::string& plug );

    // on_animation_event: graph.hxx
    void on_animation_event( const std::string& owner, const std::string& name, const value_t* params );

    // reaches: graph.hxx
    bool reaches( const std::string& entity, const std::string& plug,
        const std::string& prop, int depth = 0 ) const;

    // animated_at: graph.hxx
    bool animated_at( const std::string& path ) const;

    // audit_graph: graph.hxx
    void audit_graph( ) const;

    // walks: graph.hxx
    bool walks( const std::string& owner, const std::string& plug,
        const std::string& prop, int depth ) const;

    // test_wiring: graph.hxx
    void test_wiring( ) const;


    // skin_props: animate.hxx
    void skin_props( float dt );

    // prop_draw: models.hxx
    void prop_draw( const entity_t& owner );

    void wipe_scene( )
    {
        for ( int alpha = 0; alpha <= 14; ++alpha )
            c_engine::drop( alpha );
        m_foliage = foliage_manager_t{ };
        m_foliage_entities.clear( );
        if ( m_retail )
        {
            for ( gfx_light_t& l : m_retail->m_dynamic_lights )
                m_retail->m_dynamic.light_off( l );
            m_retail->m_dynamic_lights.clear( );
        }
        m_light_of.clear( );
        m_pfx.clear( );
        m_draws = 0;
        m_stack.clear( );
        m_sky.clear( );
        m_animated.clear( );
        m_static_draws.clear( );
        m_gate_models.clear( );
        m_play.clear( );
        m_triggers.clear( );
        m_filters.clear( );
        m_actions.clear( );
        m_delays.clear( );
        m_events.clear( );
        m_initialized.clear( );
        m_ifs.clear( );
        m_joints.clear( );
        m_prop_skels.clear( );
        m_motion_unknown = 0;
        m_motion_unread.clear( );
        m_wake_of.clear( );
        m_refs.clear( );
        m_booleans.clear( );
        m_graph.clear( );
        m_point_waves.clear( );
        m_unhandled_events = 0;
        m_unhandled_by.clear( );
        m_logic.clear( );
        m_logic_fired = 0;
        m_fired = 0;
        // The light rig and the asset substitutions are per scene, so they
        // must be dropped with it or a second level would inherit the first's.
        m_rotators.clear( );
        m_coronas.clear( );
        m_entity_world.clear( );
        m_overrides_seen = 0;
        m_overrides_placed = 0;
        m_override_components.clear( );
        m_rig.clear( );
        m_shaded.clear( );
        m_asset_objects.clear( );
        m_type_census.clear( );
        m_authored_keys.clear( );
        m_entity_type.clear( );
    }

    // bind_animations: animate.hxx
    void bind_animations( );

    // playing: animate.hxx
    int playing( ) const;

    // template_document: entities.hxx
    const value_t* template_document( const std::string& name );

    // load_entity_tree: entities.hxx
    void load_entity_tree( const char* asset, const value_t& project );

    // corona_from: entities.hxx
    static c_corona_entity::corona_t corona_from( const std::string& path, const transform_component_t& t, const corona_properties_t& c );

    // load_project: entities.hxx
    void load_project( const char* asset );

    // A model's scene materials for the skin pass (world/livery.hxx): its shaders' table 0 - the program's, the one
    // 0x5929B0 hands the material create - as descs, in shader order. A VuStaticModelAsset through 0x560C70's first
    // step, a VuAnimatedModelAsset through its load 0x5A83E0's (the same VuGfxScene load 0x5C1560, flag 1, from
    // the blob's start). The program / layout words are the platform's (0 here). False: no such asset, or a scene
    // or table that does not read.
    bool livery_scene_for( const std::string& asset, livery_scene_t& out )
    {
        out.clear( );
        std::vector< std::uint8_t > bytes;
        scene_t scene;
        if ( m_archive.read( ( "VuStaticModelAsset/" + asset ).c_str( ), bytes ) )
        {
            if ( !scene_load_static( bytes.data( ), bytes.size( ), scene ) )
                return false;
        }
        else if ( m_archive.read( ( "VuAnimatedModelAsset/" + asset ).c_str( ), bytes ) )
        {
            scene_reader_t r{ };
            r.data = bytes.data( );
            r.size = bytes.size( );
            if ( !scene_load_gfx( r, scene, 1, false ) )
                return false;
        }
        else
            return false;
        for ( const scene_shader_t& shader : scene.shaders )
        {
            livery_material_t m;
            if ( !livery_desc_of( shader.tables[ 0 ], m ) )
                return false;
            out.push_back( m );
        }
        return true;
    }

    void load( )
    {
        // Retained only as the pack opener. The front end it used to build -
        // the Screens/Background project, its fifteen screen cameras and the
        // blend between them - is banked in reference/shot.hxx.
        const std::string path = pack_path( );
        if ( path.empty( ) || !m_archive.open( path.c_str( ) ) )
            return;
        m_archive.cache_off( c_engine::option( "no-read-cache" ) != nullptr );   // diagnostic: the before of world/prewarm.hxx's measure
        m_opened = true;
        seed_random( );
    }

    // THE global VuRandom 0x736810 (m_vurandom): statically seed -1 with a zeroed table, warmed by the CRT initializer
    // 0x64B620 - then the engine init 0x566230 (from 0x4D9900) reseeds it ONCE from the platform clock:
    // fleet_random_seed(0, clock) = the clock's low + high words | 0x80000000, 40 steps. The clock is VuMetroSys slot
    // 12 0x4EC7C0 (a HOOK: QueryPerformanceCounter, 0 when it fails). Every draw after - the pfx emitters (c_effects),
    // the front end's roster picks, the AI plans (the race session) - comes from this one state, so a run's
    // sequence differs per run, as in retail. A --bench run's clock answers a FIXED 0 (retail's own failure answer)
    // so the gate stills stay reproducible.
    void seed_random( )
    {
        fleet_random_seed( m_vurandom, 0, [ ]( ) -> std::int64_t {
            if ( c_engine::option( "bench" ) != nullptr )
                return 0;
#if defined( _WIN32 )
            LARGE_INTEGER c;
            return QueryPerformanceCounter( &c ) ? static_cast< std::int64_t >( c.QuadPart ) : 0;
#else
            return 0;
#endif
        } );
        m_pfx.bind_random( &m_vurandom );
        LOG_INFO( "VuRandom 0x736810 seeded by the engine init 0x566230 from the %s clock: seed 0x%08X",
                  c_engine::option( "bench" ) != nullptr ? "fixed bench (0)" : "host", static_cast< unsigned >( m_vurandom.seed ) );
    }

    // SCAFFOLD - ours, no retail counterpart.
    //
    // A vantage for looking at a loaded scene. Retail has nothing like it: a
    // race's camera is VuBoatCamera (it needs a boat); the front end's is set by
    // VuFrontEndGameMode's SetFrontEndCamera* handlers answering the events a
    // VuSetFrontEndCameraEntity in a screen project broadcasts (no project
    // authors a VuFrontEndCameraEntity; the water agent is recreating those
    // handlers, world/frontcam.hxx). A race project authors none of them. So this orbits the bounding box of whatever the
    // entity walk actually placed. It is a measuring instrument, not a
    // recreation, and no part of it may be taken as retail behaviour.
    // SCAFFOLD - ours. A free camera for looking around a loaded level: F
    // toggles it (or start in it with --freecam); WASD moves along the view,
    // Q / E down / up, Shift is 4x; hold the right mouse button and move the
    // mouse to look. Input counts only while this process owns the foreground
    // window, and never in a --bench run (the stills must stay reproducible).
    // World up is +z, as the orbit below assumes.
    bool dev_freecam( float dt )
    {
#if defined( _WIN32 )
        if ( c_engine::option( "bench" ) != nullptr )
            return false;
        DWORD owner = 0;
        const HWND foreground = GetForegroundWindow( );
        if ( foreground != nullptr )
            GetWindowThreadProcessId( foreground, &owner );
        const bool focused = owner == GetCurrentProcessId( );
        const auto down = [ focused ]( int key ) { return focused && ( GetAsyncKeyState( key ) & 0x8000 ) != 0; };

        // Entering the free camera starts from wherever the orbit is looking.
        const auto enter = [ this ]( )
        {
            const float dx = m_target[ 0 ] - m_eye[ 0 ];
            const float dy = m_target[ 1 ] - m_eye[ 1 ];
            const float dz = m_target[ 2 ] - m_eye[ 2 ];
            m_yaw = std::atan2( dy, dx );
            m_pitch = std::atan2( dz, std::sqrt( dx * dx + dy * dy ) );
            LOG_INFO( "dev camera: FREECAM (WASD / Q E / Shift, right mouse to look, F back to the orbit)" );
        };
        const bool toggle = down( 'F' );
        if ( !m_freecam_init )
        {
            m_freecam_init = true;
            m_freecam = c_engine::option( "freecam" ) != nullptr;
            if ( m_freecam )
                enter( );
        }
        if ( toggle && !m_freecam_toggle_held )
        {
            m_freecam = !m_freecam;
            if ( m_freecam )
                enter( );
            else
                LOG_INFO( "dev camera: orbit" );
        }
        m_freecam_toggle_held = toggle;
        if ( !m_freecam )
            return false;

        POINT cursor{};
        GetCursorPos( &cursor );
        if ( down( VK_RBUTTON ) && m_freecam_looking )
        {
            m_yaw -= static_cast< float >( cursor.x - m_freecam_cursor.x ) * 0.004f;
            m_pitch -= static_cast< float >( cursor.y - m_freecam_cursor.y ) * 0.004f;
            if ( m_pitch > 1.55f )
                m_pitch = 1.55f;
            if ( m_pitch < -1.55f )
                m_pitch = -1.55f;
        }
        m_freecam_looking = down( VK_RBUTTON );
        m_freecam_cursor = cursor;

        const float forward[ 3 ] = { std::cos( m_pitch ) * std::cos( m_yaw ), std::cos( m_pitch ) * std::sin( m_yaw ), std::sin( m_pitch ) };
        // forward x up (0, 0, 1), flattened: the view's right on the ground plane.
        float right[ 3 ] = { forward[ 1 ], -forward[ 0 ], 0.0f };
        const float length = std::sqrt( right[ 0 ] * right[ 0 ] + right[ 1 ] * right[ 1 ] );
        if ( length > 0.0f )
        {
            right[ 0 ] /= length;
            right[ 1 ] /= length;
        }
        const float speed = ( down( VK_SHIFT ) ? 160.0f : 40.0f ) * dt;
        const float along = ( down( 'W' ) ? 1.0f : 0.0f ) - ( down( 'S' ) ? 1.0f : 0.0f );
        const float side = ( down( 'D' ) ? 1.0f : 0.0f ) - ( down( 'A' ) ? 1.0f : 0.0f );
        const float rise = ( down( 'E' ) ? 1.0f : 0.0f ) - ( down( 'Q' ) ? 1.0f : 0.0f );
        for ( int axis = 0; axis < 3; ++axis )
            m_eye[ axis ] += ( forward[ axis ] * along + right[ axis ] * side ) * speed;
        m_eye[ 2 ] += rise * speed;
        for ( int axis = 0; axis < 3; ++axis )
            m_target[ axis ] = m_eye[ axis ] + forward[ axis ];
        m_far = m_authored_far;
        return true;
#else
        ( void )dt;
        return false;
#endif
    }

    void dev_vantage( float dt )
    {
        if ( m_authored_camera )
            return;
        if ( m_vantage_ready && dev_freecam( dt ) )
            return;
        if ( !m_vantage_ready )
        {
            // The STARTING GRID when the project has one: the mean of its
            // VuGridPositionEntity worlds from the retail tree - on the water at
            // the start line. The mean of every placement lands off the course
            // on a long ribbon of a level (the user saw it outside the map), so
            // it is only the fallback for a project without a grid.
            double sum[ 3 ]{};
            int grid = 0;
            if ( m_tree )
            {
                const auto walk = [ & ]( const auto& self, entity_t& e ) -> void
                {
                    const transform_component_t* t = e.m_type == "VuGridPositionEntity" && !e.m_world_unknown
                        ? entity_transform( e ) : nullptr;
                    if ( t )
                    {
                        for ( int axis = 0; axis < 3; ++axis )
                            sum[ axis ] += t->world[ 12 + axis ];
                        ++grid;
                    }
                    for ( auto& child : e.m_children )
                        self( self, *child );
                };
                walk( walk, *m_tree );
            }
            if ( grid == 0 )
                for ( const auto& pair : m_entity_world )
                    for ( int axis = 0; axis < 3; ++axis )
                        sum[ axis ] += pair.second[ 12 + axis ];
            const double count = grid > 0 ? static_cast< double >( grid )
                : m_entity_world.empty( ) ? 1.0 : static_cast< double >( m_entity_world.size( ) );
            for ( int axis = 0; axis < 3; ++axis )
                m_centre[ axis ] = static_cast< float >( sum[ axis ] / count );

            // Deliberately a close vantage. The orbit must sit well inside the
            // fog's range or the fog - which is 1:1 and correct - washes the
            // whole frame to the fog colour and the viewer shows nothing.
            m_radius = 80.0f;
            if ( const char* option = c_engine::option( "vantage" ) )
            {
                const float parsed = static_cast< float >( std::atof( option ) );
                if ( parsed > 1.0f )
                    m_radius = parsed;
            }
            m_vantage_ready = true;
            LOG_INFO( "dev vantage: %s %d, centre %.0f %.0f %.0f, orbit radius %.0f (--vantage <units>)",
                grid > 0 ? "starting grid positions" : "no grid - mean of placements",
                grid > 0 ? grid : static_cast< int >( m_entity_world.size( ) ),
                m_centre[ 0 ], m_centre[ 1 ], m_centre[ 2 ], m_radius );
        }

        m_orbit += dt * 0.1f;
        m_eye[ 0 ] = m_centre[ 0 ] + std::cos( m_orbit ) * m_radius;
        m_eye[ 1 ] = m_centre[ 1 ] + std::sin( m_orbit ) * m_radius;
        m_eye[ 2 ] = m_centre[ 2 ] + m_radius * 0.4f;
        std::memcpy( m_target, m_centre, sizeof( m_target ) );
        m_far = m_authored_far;
    }

public:
    bool loaded( ) const
    {
        return m_loaded || m_title;
    }

    // VuActionGameMode's load 0x4BA060, in its order: the project by 0x4D3480 (race_project_name: GameData's Level,
    // else "Games/" + its last path part + GameType [+ Course for Slalom]) from the GameData the front end left,
    // loaded; then the game object by GameType (race_game_kind) - "Race" -> the VuRaceGame ctor 0x489030 and the
    // race session (world/session.hxx: 0x481CE0, postLoad, begin 0x4829A0); "TimeTrial" -> the same session with
    // VuTimeTrialGame's machine (0x48ED30); "Slalom" -> VuSlalomGame's (0x48BEC0); "Ghost" -> VuGhostGame 0x484A20's machine
    // table with its state handlers UNKNOWN (session.hxx: only VuGame's machines and its read slots 5 / 7 / 13 run); anything
    // else -> no game.
    // THE GAMEDATA: with --front-end-defaults, the test profile's front end (world/front.hxx: the GameConfig<Mode> /
    // BoatConfig* screens through ui_front_end_root, --boat / --skin overriding the boat screen's picks, then 0x4BF9B0's
    // data step). Else with --boat / --skin, the front end's (race_session_game_data from --mode / --race / --course /
    // --boat / --skin - the roster drawn from the shared VuRandom). Without them (the gates' bench) there is no front
    // end run and retail has no counterpart (its dev config's ActionGameData is the null container,
    // 0x4FDB70): SCAFFOLD, ours - GameData {Level: --race, GameType: --mode (else "Race"), Course: --course}, the
    // inputs the old Games/<track><mode> path took; with Level a bare track name 0x4D3480 names the same projects.
    void load_background( );

    // A motion target moved (session.hxx race_session_key_motion): the animated model component's draw matrix 0x61DA50
    // = fromScale( transform +0xB0 ) x world +0x50 (transform_draw_matrix) into its item - a rigid (one-bone) item's
    // placements follow it on its next skin; a static model's placements through prop_draw. A streamed (cloned) item that
    // is not playing keeps its placement (the renderer's - flagged).
    void prop_moved( const entity_t& owner )
    {
        const transform_component_t* t = entity_transform( const_cast< entity_t& >( owner ) );
        if ( !t )
            return;
        const std::string path = entity_path( owner );
        for ( animated_t& item : m_animated )
            if ( item.path == path )
            {
                transform_draw_matrix( *t, item.world );
                const auto box = m_scene_aabbs.find( item.asset );
                scene_component_aabb( item.aabb, box != m_scene_aabbs.end( ) ? box->second.data( ) : scene_zero_aabb( ), item.world, false );
            }
        prop_draw( owner );
    }

    // An entity's graph path: its names below the project root, '/'-joined (the event graph's key).
    static std::string entity_path( const entity_t& owner )
    {
        std::string path;
        for ( const entity_t* e = &owner; e && e->m_parent; e = e->m_parent )
            path = path.empty( ) ? e->m_name : e->m_name + "/" + path;
        return path;
    }
    int m_loading_project = 0;                          // VuActionGameMode +0x38: the id in m_menu_projects
    std::string loading_screen_name( ) const;
    void action_start( value_t& game_data, const race_session_dbs_t& dbs, const std::function< void( ) >& level );

    void load_scene( const char* track, const char* mode, const char* course = nullptr )
    {
        if ( !m_opened )
            load( );
        boxes_start( );
        saves_start( );
        if ( !m_sorted )
        {
            void* device = nullptr;
            void* context = nullptr;
            c_engine::api( device, context );
            if ( device )
            {
                m_sorted = std::make_unique< gfx_sorted_t >( device, context );
                c_engine::sorted( []( void* u, const sorted_pass_t& pass ) {
                    c_world& w = *static_cast< c_world* >( u );
                    w.m_sorted->run( pass, w.m_far );
                }, this );
#if HYDRO_UI_PASS
                m_ui_pass = std::make_unique< gfx_ui_pass_t >( device, context, [ this ]( const std::string& asset, std::vector< std::uint8_t >& out ) { return m_archive.read( asset.c_str( ), out ); } );
                c_engine::overlay( []( void* u ) { static_cast< c_world* >( u )->ui_frame( ); static_cast< c_world* >( u )->load_close( ); }, this );
#endif
            }
        }
        if ( !m_modes.m_factory )
            modes_bind( );
        // 0x4CBD48: a normal launch's first mode (world/title.hxx). The command line's race stays for the tests.
        if ( title_launch( ) )
        {
            m_modes.m_next = "TitleSequence";
            m_modes.change( );
            return;
        }
        // Ours (a test driver): `--menu` starts at the front end.
        if ( c_engine::option( "menu" ) != nullptr && !m_has_chosen )
        {
            if ( !m_opened )
                load( );
            m_modes.m_next = "FrontEnd";
            m_modes.change( );
            return;
        }
        if ( c_engine::option( "front-end" ) != nullptr )
        {
            load_background( );
            return;
        }
        audio_race_release( );
        m_race = race_session_t{ };
        race_session_dbs_t dbs = race_dbs( );
        const auto text = []( const char* v ) { return std::string( v ? v : "" ); };
        const bool defaults = c_engine::option( "front-end-defaults" ) != nullptr;
        const bool race = m_has_chosen || defaults || c_engine::option( "boat" ) != nullptr || c_engine::option( "skin" ) != nullptr;
        const std::shared_ptr< value_t > keep = std::make_shared< value_t >( );   // `level` may run frames later (action_start)
        value_t& util = *keep;
        value_t& game_data = ui_json_child( util, "GameData" );
        bool front_end = false;
        if ( m_has_chosen )   // the mode change's: 0x4BF9B0 built it
        {
            game_data = m_chosen;
            front_end = true;
        }
        else if ( defaults )   // the test profile's front end (world/front.hxx); --boat / --skin override its picks
            front_end = front_end_defaults( text( mode ), text( track ), text( course ), dbs, game_data );
        else if ( race )
            front_end = race_session_game_data( text( mode ), text( track ), text( course ), text( c_engine::option( "boat" ) ),
                                                text( c_engine::option( "skin" ) ), dbs, m_vurandom, game_data, [ this ]( const char* id ) -> std::string {
                                                    string_db_ready( );
                                                    return string_db_get( m_string_db, id ? id : "" );
                                                } );
        if ( !front_end )
        {
            game_data = value_t{ };
            ui_json_set_string( ui_json_child( game_data, "Level" ), text( track ).c_str( ) );
            ui_json_set_string( ui_json_child( game_data, "GameType" ), mode != nullptr && mode[ 0 ] != '\0' ? mode : "Race" );
            if ( course != nullptr && course[ 0 ] != '\0' )
                ui_json_set_string( ui_json_child( game_data, "Course" ), course );
        }
        // VuActionGameMode 0x4BA060 (LoadLevel's enter): the body below. A front-end race runs it through the action mode
        // (world/action.hxx); every other path (the scaffold, --front-end-defaults to a non-race) calls it directly.
        const auto level = [ this, keep, dbs, race, front_end ]( )
        {
        value_t& util = *keep;
        value_t& game_data = ui_json_child( util, "GameData" );
        const std::string name = race_project_name( util, nullptr, [ this ]( const std::string& type, const std::string& n ) {
            for ( const std::string& rest : m_archive.names( type + "/" + n ) )   // names() strips the prefix: exact = ""
                if ( rest.empty( ) )
                    return true;
            return false;
        } );
        const std::string path = "VuProjectAsset/" + name;
        m_load_start = trace::now( );   // ours: world/prewarm.hxx
        m_archive.watch_late( false );
        m_archive.cache_begin( );
        wipe_scene( );
        m_vantage_ready = false;
        m_authored_camera = false;
        m_authored_far = 500.0f;
        // A race defers OnProjectInitialized to retail's place (0x4BA060: after the boats' load and the project's
        // gameInitialize, before begin - race_session_start's callback); otherwise it goes out at the end of the load.
        // g_vugameutil +0x50 as the game-tier logic filters read it (world/logic.hxx logic_game_t).
        m_game_util = util;
        m_logic_game.game_data = &m_game_util;
        m_logic_game.unrecreated = &m_logic_unrecreated;
        // The entity repository g 0x759080 vt+0x28 and retail memory, over the race's model: an event's entity is a
        // boat's token (session.hxx race_entity_token); its words are the session's (a boat's +0x220 driver, the
        // driver's vtable) or, failing those, the boat entity's own image (+0 its vtable, +0x4AC its lap - the
        // VuOncePerLapFilterEntity 0x42D6E0 read). Anything else: 0 (the filters count it unrecreated).
        m_logic_game.user = &m_race;
        m_logic_game.find = []( void* u, std::uint32_t hash ) -> std::uint32_t {
            return race_entity_of_token( *static_cast< race_session_t* >( u ), hash ) >= 0 ? hash : 0u;
        };
        m_logic_game.word = []( void* u, std::uint32_t address ) -> std::uint32_t {
            race_session_t& rs = *static_cast< race_session_t* >( u );
            const auto w = rs.words.find( address );
            if ( w != rs.words.end( ) )
                return w->second;
            const int k = race_entity_of_token( rs, address & ~0x000FFFFFu );
            const std::uint32_t at = address & 0x000FFFFFu;
            if ( k < 0 || rs.boats[ static_cast< std::size_t >( k ) ]->graph.objects.empty( ) )
                return 0u;
            const std::vector< std::uint8_t >& image = rs.boats[ static_cast< std::size_t >( k ) ]->graph.objects[ 0 ].image;
            return at + 4u <= image.size( ) ? load_word( image.data( ), at ) : 0u;
        };
        const race_game_kind_t game_kind = race_game_kind( race_game_data_text( util, nullptr, "GameType" ) );
        m_defer_project_initialized = race && front_end && ( game_kind == race_game_kind_t::race || game_kind == race_game_kind_t::time_trial ||
                                                              game_kind == race_game_kind_t::slalom || game_kind == race_game_kind_t::ghost );
        m_project_initialized = false;
        load_project( path.c_str( ) );
        m_loaded = true;
        LOG_SUCCESS( "scene %s (0x4D3480 from the %s GameData)", name.c_str( ), front_end ? "front end's" : "scaffold" );
        const std::string type = race_game_data_text( util, nullptr, "GameType" );
        switch ( race_game_kind( type ) )
        {
        case race_game_kind_t::race:
        case race_game_kind_t::time_trial:   // VuTimeTrialGame 0x48ED30: its machine (rules.hxx), slots 13 / 5 (start.hxx)
        case race_game_kind_t::slalom:       // VuSlalomGame 0x48BEC0: its machine (rules.hxx), its course (slalom.hxx), slots 13 / 5
        case race_game_kind_t::ghost:        // VuGhostGame 0x484A20: its machine's table; its handlers UNKNOWN (session.hxx)
            if ( front_end )
                race_switch_on( game_data, dbs, type );
            break;
        case race_game_kind_t::none:
            LOG_INFO( "0x4BA060: GameType '%s' makes no game object", type.c_str( ) );
            break;
        default:
            LOG_WARNING( "0x4BA060: the %s game's ctor (0x48BEC0 / 0x48ED30 / 0x484A20) is NOT recreated - no game object", type.c_str( ) );
            break;
        }
        if ( race )
            prewarm( path );
        saves_commit( );   // 0x4BA396 / 0x4BA3A7, at the load's end
        m_load_settle = 1;
        m_load_race = race;
        };
        m_action.reset( );
        if ( race && front_end )
            action_start( game_data, dbs, level );
        else
            level( );
    }

    // BoatDB / TrackDB / ConstantDB (and SkinDB for the skin pass) from the pack.
    race_session_dbs_t race_dbs( )
    {
        const auto db = [ this ]( const char* asset, value_t& out ) -> const value_t*
        {
            std::vector< std::uint8_t > bytes;
            if ( !m_archive.read( asset, bytes ) )
                return nullptr;
            out = c_reader( bytes ).parse( );
            return &out;
        };
        race_session_dbs_t dbs;
        dbs.boat_db = db( "VuDBAsset/BoatDB", m_boat_db );
        dbs.track_db = db( "VuDBAsset/TrackDB", m_track_db );
        dbs.constant_db = db( "VuDBAsset/ConstantDB", m_constant_db );
        db( "VuDBAsset/SkinDB", m_skin_db );
        return dbs;
    }

    // The race (world/session.hxx) on the front end's GameData, after the project load.
    void race_switch_on( const value_t& game_data, const race_session_dbs_t& dbs, const std::string& mode )
    {
        if ( !m_tree )
        {
            LOG_WARNING( "race: the project's entity tree did not load; no race" );
            if ( !m_project_initialized )
                project_initialized( );
            return;
        }
        m_race.world.triggers = [ this ] { race_triggers( ); };
        m_race.world.prop_draw = [ this ]( const entity_t& owner ) { prop_draw( owner ); };
        m_race.world.prop_drawn = [ this ]( const entity_t& owner, bool on ) {
            for ( static_draw_item_t& item : m_static_draws )
                if ( item.owner == &owner )
                    item.off = !on;
        };
        m_race.world.fire = [ this ]( const entity_t& owner, const char* plug ) { fire( entity_path( owner ), plug ); };
        m_race.world.sound = &m_sound;
        saves_bind( );
        m_race.world.prop_moved = [ this ]( const entity_t& owner ) { prop_moved( owner ); };
        m_race.world.attach_update = [ this ]( const entity_t& parent, const float* m, const float* l, const float* a ) { m_joints.parent_moved( parent, m, l, a ); };
        m_race.world.motion_release = [ this ]( const entity_t& e ) { return motion_release( e ); };
        // VuRaceGame's ctor 0x489030 loads its three HUD projects (0x4B4360) - before the boat load; VuTimeTrialGame's 0x48ED30
        // its own three (game_mode_defs: HUDs/TimeTrial*).
        load_huds( mode == "TimeTrial" ? game_mode_defs( )[ 1 ].huds : mode == "Slalom" ? game_mode_defs( )[ 0 ].huds
                   : mode == "Ghost" ? game_mode_defs( )[ 2 ].huds : k_race_hud_projects );
        m_race.world.hud = [ this ]( int project, race_hud_verb_t verb, float step ) { hud( project, verb, step ); };
        m_race.world.broadcast = [ this ]( const char* name, const ui_params_t* params ) { race_broadcast( name, params ); };
        // The VuPfx runtime / manager before the boats' postLoad (its Pfx fill creates systems - session.hxx
        // race_session_bind_pfx_fill); scene_frame refreshes them each frame.
        m_race.world.pfx = m_pfx.runtime( );
        m_race.world.pfx_manager = m_pfx.manager( );
        m_race.world.pfx_ops = m_pfx.manager_ops( );
        vo_ready( );
        m_race.world.vo = &m_vo;
        m_race.world.vo_hooks = &m_vo_hooks;
        m_race.world.string_db = [ this ]( const char* id ) {
            string_db_ready( );
            return string_db_get( m_string_db, id ? id : "" );
        };
        const bool started = race_session_start( m_race, mode, game_data, dbs, m_archive, *m_tree, track( ), m_vurandom,
                                                 [ this ] { project_initialized( ); } );
        if ( !m_project_initialized )
            project_initialized( );   // the session stopped before 0x4BA060 reached it: the event still goes out
        if ( !started )
            return;
        bind_game_screens( );
        // THE TEST INPUT (ours, flagged): --input-script answers the platform input hook from a file (world/drive.hxx).
        if ( const char* script = c_engine::option( "input-script" ) )
        {
            auto loaded = std::make_shared< race_input_script_t >( );
            if ( race_input_script_load( script, *loaded ) )
            {
                m_race.input_script = loaded;
                LOG_WARNING( "race: TEST INPUT - the human pad answered from %s (%d keys), not the device", script, static_cast< int >( loaded->keys.size( ) ) );
            }
            else
                LOG_ERROR( "race: --input-script %s did not load (no keys) - the device answers", script );
        }
        m_race.autopilot = c_engine::option( "autopilot" ) != nullptr;
        m_race.autopilot_keys = c_engine::option( "autopilot-keys" ) != nullptr;
        c_engine::display( m_race.world.display_w, m_race.world.display_h );
        if ( const char* keys = c_engine::option( "keys" ) )
        {
            std::istringstream list( keys );
            std::string one;
            while ( std::getline( list, one, ',' ) )
            {
                const std::size_t a = one.find( ':' ), b = one.rfind( ':' );
                if ( a != std::string::npos && b > a )
                    m_race.key_script.push_back( { std::atoi( one.c_str( ) ), input_key_index( one.substr( a + 1, b - a - 1 ).c_str( ) ), one[ b + 1 ] == '1' } );
            }
        }
        // The queries' view of VuWater as the load left it: the race's first frame reads VuWater (DynamicsSync,
        // Decision) before its first "Water" phase rebuilds the view.
        water_view_build( m_water, m_water_view );
        // The hulls: each boat's three model instances (+0x2A4 / +0x2A8 / +0x2AC from BoatDB's Model Asset / LOD 1 /
        // LOD 2 Model Asset - the instance loads 0x5322C0 / 0x520080 are the rendering layer: our model path) placed
        // at the draw 0x41EAE0's matrix, hidden until race_draw shows the instance the draw picks. The SKIN is the
        // skin pass 0x421490 (world/livery.hxx, 1:1): the last step of 0x420A70, so it is reached only when the
        // sections load ran to its end (b.sections); the Skin watcher's earlier run (0x481CE0 sets Skin before the
        // models load) finds the instances' scenes null and leaves every skin empty. Until the boat agent's
        // collision-mesh reader lets 0x420A70 finish, the hulls therefore draw their own materials (the
        // Boat_proxy/Proxy_diffuse placeholder) - retail's state at that point, not a stand-in. The damage items'
        // skins (+0x238, 0x4119F0, entry["Dest"]) are in the same pass, one map per item for its instance's +8. The
        // pass reads "Dest" on the items only: the Breakable Mesh Asset's parts (debris +4) keep their own materials.
        // race_draw moves the shown instance each frame (0x41EAE0's matrix).
        m_race.boat_models = [ this ]( std::size_t k ) { race_boat_models( k ); };
        for ( std::size_t k = 0; k < m_race.boats.size( ); ++k )
            m_race.boat_models( k );
    }

    void race_boat_models( std::size_t k )
    {
        race_session_boat_t& b = *m_race.boats[ k ];
        const std::uint8_t* transform = m_race.start_boats[ k ].transform;
        if ( !transform )
            return;
        float m[ 16 ];
        race_boat_draw_matrix( b.graph.objects[ 0 ].image.data( ), transform, m );
        const int at[ 3 ] = { 0xC4, 0xDC, 0xF4 };
        std::vector< livery_draw_t > draws[ 3 ];
        std::vector< scene_table_t > skin_tables[ 3 ];
        m_retail_boats.resize( m_race.boats.size( ) );
        m_retail_boats[ k ] = std::make_unique< gfx_retail_boat_t >( );
        gfx_retail_boat_t* retail_boat = m_retail_boats[ k ].get( );
        int skinned = 0;
        std::vector< livery_scene_t > piece_scenes( b.debris.pieces.size( ) );
        std::vector< std::vector< scene_table_t > > piece_tables( b.debris.pieces.size( ) );
        if ( b.sections )
        {
            livery_scene_t scenes[ 3 ];
            const livery_scene_t* pointers[ 3 ] = { };
            for ( int i = 0; i < 3; ++i )
                if ( livery_scene_for( b.io.boat_strings[ at[ i ] ], scenes[ i ] ) )
                    pointers[ i ] = &scenes[ i ];
            std::vector< std::vector< livery_material_t > > skins;
            std::vector< const livery_scene_t* > piece_pointers( piece_scenes.size( ), nullptr );
            for ( std::size_t j = 0; j < piece_scenes.size( ); ++j )
                if ( livery_scene_for( b.debris.pieces[ j ]->asset, piece_scenes[ j ] ) )
                    piece_pointers[ j ] = &piece_scenes[ j ];
            if ( livery_pass( m_skin_db.tag == 6 ? &m_skin_db : nullptr, b.skin, pointers, piece_pointers, skins ) )
            {
                for ( int i = 0; i < 3; ++i )
                    for ( std::size_t s = 0; pointers[ i ] && s < skins[ i ].size( ) && s < scenes[ i ].size( ); ++s )
                    {
                        draws[ i ].push_back( livery_draw_of( scenes[ i ][ s ], skins[ static_cast< std::size_t >( i ) ][ s ] ) );
                        skinned += draws[ i ].back( ).texture_set ? 1 : 0;
                        skin_tables[ i ].emplace_back( );
                        livery_table_of( skins[ static_cast< std::size_t >( i ) ][ s ], skin_tables[ i ].back( ) );
                    }
                for ( std::size_t j = 0; j < piece_tables.size( ); ++j )
                    for ( const livery_material_t& material : skins[ 3 + j ] )
                    {
                        piece_tables[ j ].emplace_back( );
                        livery_table_of( material, piece_tables[ j ].back( ) );
                    }
            }
            else
                LOG_WARNING( "race: %s skin pass 0x421490 UNKNOWN (a texture name of 64 bytes or more: strcpy_s's invalid-parameter path)",
                             b.name.c_str( ) );
        }
        for ( int i = 0; i < 3; ++i )
        {
            const std::string& asset = b.io.boat_strings[ at[ i ] ];
            if ( asset.empty( ) )
                continue;
            // The three instances on retail's path (stage.hxx): gMatrixArray in the vertex shader for the two animated ones, each skin's materials through the instance's map.
            if ( !m_retail )
                continue;
            gfx_retail_boat_t& r = *retail_boat;
            const gfx_retail_model_t* model = m_retail->record( asset );
            if ( model == nullptr )
                continue;
            for ( std::size_t s = 0; s < skin_tables[ i ].size( ) && s < model->m_program_ids.size( ); ++s )
                r.m_maps[ i ].m_ids[ static_cast< std::uint32_t >( model->m_scene.shaders[ s ].index ) ] = m_retail->skinned_material( *model, s, skin_tables[ i ][ s ] );
            if ( i == 2 )
            {
                gfx_scene_view_attach( r.m_low, model->m_view );
                r.m_low.m_map = r.m_maps[ 2 ].m_ids.empty( ) ? nullptr : &r.m_maps[ 2 ];
            }
            else
            {
                gfx_animated_model_t& a = i == 0 ? r.m_high : r.m_middle;
                gfx_scene_view_attach( a, model->m_view );
                a.m_map = r.m_maps[ i ].m_ids.empty( ) ? nullptr : &r.m_maps[ i ];
            }
        }
        // The items' maps: 0x4119F0's skin per item, in shader order, on the item's own model (bound later, world/pieces.hxx's order).
        if ( m_retail )
        {
            retail_boat->m_pieces.resize( piece_tables.size( ) );
            int piece_skins = 0;
            for ( std::size_t j = 0; j < piece_tables.size( ); ++j )
            {
                race_piece_t& piece = *b.debris.pieces[ j ];
                gfx_retail_map_t& map = retail_boat->m_pieces[ j ];
                const gfx_retail_model_t* model = m_retail->record( piece.asset );
                for ( std::size_t s = 0; model && s < piece_tables[ j ].size( ) && s < model->m_program_ids.size( ); ++s )
                    map.m_ids[ static_cast< std::uint32_t >( model->m_scene.shaders[ s ].index ) ] = m_retail->skinned_material( *model, s, piece_tables[ j ][ s ] );
                piece.skin = map.m_ids.empty( ) ? nullptr : &map;
                if ( piece.bound )
                    piece.model.m_map = piece.skin;
                piece_skins += piece.skin ? 1 : 0;
            }
            LOG_INFO( "race: %s damage items' skins 0x4119F0: %d of %u", b.name.c_str( ), piece_skins, static_cast< unsigned >( piece_tables.size( ) ) );
        }
        b.shown = -1;
        LOG_INFO( "race: %s hull at %.1f %.1f %.1f - models '%s' / '%s' / '%s', skin '%s': %s", b.name.c_str( ), m[ 12 ], m[ 13 ], m[ 14 ],
                  b.io.boat_strings[ 0xC4 ].c_str( ), b.io.boat_strings[ 0xDC ].c_str( ), b.io.boat_strings[ 0xF4 ].c_str( ), b.skin.c_str( ),
                  b.sections ? ( skinned ? "skin pass 0x421490 applied" : "skin pass 0x421490 ran, no texture changed" )
                             : "skin pass 0x421490 not reached (0x420A70 stopped) - the models' own materials" );
    }

    // Per frame: the draw 0x41EAE0's instance choice against this frame's eye, and its matrix: the transform's world
    // (+0x50) . translation( boat +0x49C ), rebuilt each draw (0x41EB47 .. 0x41EB8E) - the placed instance follows the boat.
    // Our model path keeps a part's node matrix per placement (retail's instance applies it under 0x532AD0 / 0x520130).
    // Each view (0x41EAE0, damage pieces 0x4121C0 apart): the instance by distance, reflection instance 2 unless +0x466; the colour 0x41B310 between +0x114 and +0x118 by +0x2B4; the alpha +0x2C8 x 255
    // (0x80 with +0x466); 0x532AD0 / 0x520130 under 0x41EB7C's matrix. The middle instance's palette is the first's (0x532990, Build step 4).
    void retail_boats( gfx_sort_t& sort, const gfx_draw_params_t& p )
    {
        for ( std::size_t k = 0; k < m_race.boats.size( ) && k < m_retail_boats.size( ) && ( m_race.active || m_race.dock ); ++k )
        {
            race_session_boat_t& b = *m_race.boats[ k ];
            const std::uint8_t* transform = m_race.start_boats[ k ].transform;
            if ( !transform || !m_retail_boats[ k ] || !b.rig.model )
                continue;
            const std::uint8_t* boat = b.graph.objects[ 0 ].image.data( );
            gfx_retail_boat_t& r = *m_retail_boats[ k ];
            // The draw manager's leaf 0x5A7A90: the component's draw only when (its mask +0x1C & the pass's +0x18) == the
            // pass's. The boat's Vu3dDrawComponent (+0x6C) is made with Reflect 0 (ctor push 0 at 0x41BFE5 -> 0x531A40) and
            // the race boats' documents carry no Components: in a race no boat reaches the reflection pass.
            if ( p.m_reflecting )
            {
                const int draw = race_session_ref( b.graph, 0, 0x6C );
                const std::uint8_t reflect = draw >= 0 ? b.graph.objects[ static_cast< std::size_t >( draw ) ].image[ 0x1C ] : 0u;
                if ( ( reflect & 1u ) == 0u )
                    continue;
            }
            if ( b.ghost )   // slot 12 0x422590: the fade, then 0x41EAE0
            {
                const std::size_t human = race_ghost_human( m_race );
                ghost_boat_fade( b.graph.objects[ 0 ].image.data( ), transform, human < m_race.start_boats.size( ) ? m_race.start_boats[ human ].transform : nullptr );
            }
            int pick = race_boat_draw_instance( boat, transform, p.m_eye );
            if ( pick < 0 )
                continue;
            if ( p.m_reflecting )
            {
                if ( boat[ 0x466 ] )
                    continue;
                pick = 2;
            }
            float m[ 16 ];
            race_boat_draw_matrix( boat, transform, m );
            float t;
            std::memcpy( &t, boat + 0x2B4, 4 );
            std::uint8_t colour[ 4 ];
            for ( int c = 0; c < 4; ++c )
                colour[ c ] = static_cast< std::uint8_t >( _mm_cvtss_si32( _mm_set_ss( static_cast< float >( boat[ 0x114 + c ] ) * ( 1.0f - t ) + static_cast< float >( boat[ 0x118 + c ] ) * t ) ) & 0xFF );
            float alpha;
            std::memcpy( &alpha, boat + 0x2C8, 4 );
            colour[ 3 ] = boat[ 0x466 ] ? 0x80u : static_cast< std::uint8_t >( _mm_cvtss_si32( _mm_set_ss( alpha * 255.0f ) ) & 0xFF );
            std::uint32_t packed;
            std::memcpy( &packed, colour, 4 );
            if ( pick == 2 )
            {
                r.m_low.m_colour = packed;
                r.m_low.m_byte_1c = 1u;
                r.m_low.draw( sort, m, p );
                continue;
            }
            const skel_instance_t& pose = b.rig.model->instance;
            const std::vector< float >& palette = pose.palette[ pose.word28 ];
            gfx_animated_model_t& a = pick == 0 ? r.m_high : r.m_middle;
            a.m_colour = packed;
            a.m_byte = 1u;
            a.m_model_word = static_cast< std::uint32_t >( palette.size( ) / 16 );
            a.m_bones = m_retail->palette_id( palette.data( ) );
            a.draw( sort, m, p );
        }
    }
    void race_draw( )
    {
    }

    // SCAFFOLD - ours. The per-frame order below is NOT retail's frame; retail
    // runs these off VuTickManager phases that have not been transliterated.
    // Every function it calls is 1:1, but the sequence is ours and proves
    // nothing about ordering.
    // The water surfaces on screen: 0x5979C0's body for our one viewport (grid.hxx water_grid_frame), then our
    // draw. The frustum block is 0x50C550's, fed from OUR camera (the dev vantage: eye / target, the
    // viewport's fov_y 1.05, near 0.5, the display's aspect; retail's +384 is tanf of the horizontal half
    // angle).
    // build_dt: the "Build" phase's (VuWaterTexture's clock 0x607D00); decision_dt: the "Decision" phase's (VuGfxSort's
    // gTime 0x53ACA0) - see phase_dt.
    void water_draw( float build_dt, float decision_dt )
    {
        if ( m_water.surfaces.empty( ) )
            return;
        float fw[ 3 ] = { m_target[ 0 ] - m_eye[ 0 ], m_target[ 1 ] - m_eye[ 1 ], m_target[ 2 ] - m_eye[ 2 ] };
        const float fl = std::sqrt( fw[ 0 ] * fw[ 0 ] + fw[ 1 ] * fw[ 1 ] + fw[ 2 ] * fw[ 2 ] );
        if ( !( fl > 0.0f ) )
            return;
        for ( float& c : fw )
            c /= fl;
        float rt[ 3 ] = { fw[ 1 ], -fw[ 0 ], 0.0f };
        const float rl = std::sqrt( rt[ 0 ] * rt[ 0 ] + rt[ 1 ] * rt[ 1 ] );
        if ( rl > 0.0f )
        {
            rt[ 0 ] /= rl;
            rt[ 1 ] /= rl;
        }
        else
            rt[ 0 ] = 1.0f;
        const float up[ 3 ] = { rt[ 1 ] * fw[ 2 ] - rt[ 2 ] * fw[ 1 ], rt[ 2 ] * fw[ 0 ] - rt[ 0 ] * fw[ 2 ], rt[ 0 ] * fw[ 1 ] - rt[ 1 ] * fw[ 0 ] };
        const float aspect = static_cast< float >( m_race.world.display_w ) / static_cast< float >( m_race.world.display_h );
        const water_frustum_t cam = water_frustum_build( m_eye, rt, fw, up, aspect, m_lens_near, m_far, m_lens_tan * aspect );
        {
            const spikes::scope_t spike( spikes::k_water_grid );
            water_grid_frame( m_grid, cam, m_water, &m_water_view, m_grid_frame );
            spikes::count( spikes::c_water_vertices, static_cast< std::uint32_t >( m_grid_frame.vertices.size( ) ) );
        }
        const spikes::scope_t spike( spikes::k_water_stage );
        water_stage_frame( build_dt, decision_dt );
    }
    // The frame's water on retail's programs (world/waterpass.hxx). The record is 0x53ABA0's statics 0x7596E0: 0x52F690 at the camera's eye (0x5588B0 runs it each view), the blender when a race
    // owns one; without a race the settings entity applied at load stands for it.
    void water_stage_frame( float build_dt, float decision_dt )
    {
        water_stage_attach( );
        if ( m_water_texture_set )
            m_stage.wave_settings( m_water_texture );
        water_stage_view( build_dt, decision_dt );
    }
    // Once per stage; world/prewarm.hxx calls it at the load, the first frame otherwise.
    void water_stage_attach( )
    {
        if ( !m_stage_attached )
        {
            water_pass_source_t source;
            source.m_read = [ this ]( const std::string& entry, std::vector< std::uint8_t >& out ) { return m_archive.read( entry.c_str( ), out ); };
            source.m_cube = [ this ]( const std::string& name ) -> const gfx_texture_t* { return m_retail ? m_retail->cube_named( name ) : nullptr; };
            m_stage.attach( source );
            m_stage_attached = true;
        }
        if ( !m_stage_bound )
        {
            for ( const water_built_t::entity_ref_t& ref : m_water.entities )
                if ( ref.surface >= 0 )
                    m_stage.surface( ref.surface, static_cast< const water_entity_state_t* >( static_cast< const entity_t* >( ref.entity )->m_state.get( ) )->shader_loads, m_water.render_flags );
            m_stage_bound = true;
            LOG_INFO( "water: %d surfaces on %d retail shaders", static_cast< int >( m_stage.m_surface_shader.size( ) ), static_cast< int >( m_stage.m_pass->m_shaders.size( ) ) );
        }
    }
    void water_stage_view( float build_dt, float decision_dt )
    {
        std::uint32_t record[ 22 ];
        std::memcpy( record, m_gfx_record, sizeof( record ) );
        if ( m_race.active )
        {
            const float eye[ 4 ] = { m_eye[ 0 ], m_eye[ 1 ], m_eye[ 2 ], 0.0f };
            gfx_blend( m_race.blender, eye, record );
        }
        water_pass_view_t view{ };
        std::memcpy( view.m_light, m_lights.direction, 12 );
        std::memcpy( &view.m_fog_start, &record[ 2 ], 4 );
        std::memcpy( &view.m_fog_end, &record[ 3 ], 4 );
        std::memcpy( view.m_fog_colour, &record[ 4 ], 4 );
        std::memcpy( view.m_statics.m_ambient, &record[ 10 ], 4 );
        std::memcpy( view.m_statics.m_diffuse, &record[ 11 ], 4 );
        std::memcpy( view.m_statics.m_foam_ambient, &record[ 12 ], 4 );
        std::memcpy( view.m_statics.m_foam_diffuse, &record[ 13 ], 4 );
        std::memcpy( &view.m_statics.m_foam_size, &record[ 14 ], 4 );
        std::memcpy( view.m_statics.m_decal_ambient, &record[ 15 ], 4 );
        std::memcpy( view.m_statics.m_decal_diffuse, &record[ 16 ], 4 );
        m_stage.frame( build_dt, m_grid_frame, view, m_water.render_flags[ 2 ] != 0u );
        c_engine::clear_colour( &record[ 1 ] );
        water_reflection_plane_tick( m_reflection_plane, &m_water, m_eye );
        c_engine::reflection_plane( m_reflection_plane.m_plane );
        if ( m_retail )
        {
            m_retail->m_plane = m_reflection_plane.m_plane;
            m_retail->m_blur = m_race.active ? m_race.viewport_blur : 0.0f;
        }
        if ( m_retail && m_race.active && m_race.slalom_draw )
            for ( const slalom_gate_t& g : m_race.slalom_gates )   // the gates' instances +0xA8 / +0xC8: their Model Asset watchers, at the load in retail
                for ( const std::string* name : { &g.model, &g.reflection } )
                    if ( gfx_static_model_t& model = m_gate_models[ *name ]; !model.m_scene )   // the draw's own m_gate_models[ ] may have made the entry: an entry is not an attach
                    {
                        if ( const gfx_scene_view_t* v = name->empty( ) ? nullptr : m_retail->model( *name ) )
                            gfx_scene_view_attach( model, *v );
                    }
        if ( m_retail )
            m_retail->frame( decision_dt, record, m_far, m_lights );
    }
    // The static model components on retail's path: the frame's walk, each component's draw 0x5B0730. The list stands for the draw manager's tree.
    void retail_attach( )
    {
        void* device = nullptr;
        void* context = nullptr;
        void* mirror = nullptr;
        c_engine::device( device, context, mirror );
        if ( device == nullptr )
            return;   // the self-test's scenes have no window
        m_retail = std::make_unique< gfx_retail_t >( device, context );
        m_retail->m_read = [ this ]( const std::string& entry, std::vector< std::uint8_t >& out ) { return m_archive.read( entry.c_str( ), out ); };
        m_retail->m_cube_name = [ this ]( const std::string& name ) { return m_rig.substitute( "VuCubeTextureAsset", name ); };
        m_retail->m_draw = [ this ]( gfx_sort_t& sort, const gfx_draw_params_t& p ) {
            // The walk 0x5A7B30's seventh plane in the reflection pass (0x5A75E0 adds the clip plane +0x1C): a drawable whose
            // world box is wholly behind it (0x562510 = -1) is not reached. Our flat lists stand for the tree (the camera's
            // six planes are left to the parts' own tests, as before).
            const auto below = [ &p ]( const float* aabb ) {
                return p.m_reflecting && dbrt_plane_box( aabb, aabb + 4, p.m_clip, dbrt_plane_sign( p.m_clip ) ) == -1;
            };
            for ( static_draw_item_t& item : m_static_draws )
                if ( item.retail && !item.off && ( ( p.m_reflecting & item.draw.reflect ) == p.m_reflecting ) && !below( item.aabb ) )
                {
                    item.retail->m_draw = &item.draw;
                    item.retail->draw( sort, p );
                }
            retail_boats( sort, p );
            if ( m_poster_on )   // VuPosterEntity's draw 0x43AEA0
            {
                m_poster_model.m_colour = m_poster_colour;
                m_poster_model.draw( sort, m_poster_matrix, p );
            }
            menu_trophy_draw( sort, p );
            for ( foliage_entity_t& f : m_foliage_entities )
                if ( ( p.m_reflecting & f.m_reflect ) == p.m_reflecting )
                    f.draw( p.m_eye, p.m_eye );
            for ( animated_t& item : m_animated )
            {
                if ( !item.visible )
                    continue;
                const animated_draw_t s = animated_model_select( item.draw, item.aabb, item.aabb + 4, p.m_eye, p.m_skip_models != 0u );
                if ( !s.drawn || !item.retail || ( p.m_reflecting & item.draw.reflect ) != p.m_reflecting || below( item.aabb ) )
                    continue;
                const std::vector< float >* palette = prop_palette( item );
                if ( palette == nullptr )
                    continue;   // no instance: nothing to pose it with (UNKNOWN, retail always has one)
                item.retail->m_colour = s.color;
                item.retail->m_byte = s.dynamic_lighting;
                item.retail->m_model_word = static_cast< std::uint32_t >( palette->size( ) / 16 );
                item.retail->m_bones = m_retail->palette_id( palette->data( ) );
                item.retail->draw( sort, item.world, p );
            }
            if ( m_race.active )
                race_session_debris_draw( m_race, sort, p );
            if ( m_race.active && m_race.slalom_draw )   // VuSlalomGame +0x744's draw 0x48E680: 0x440050's +0xC0 / +0xE0 = -1, then 0x520130
            {
                slalom_gate_draw_t gates[ 8 ];
                const int n = slalom_draw_gates( m_race.slalom, p.m_reflecting != 0, gates );
                for ( int k = 0; k < n; ++k )
                {
                    gfx_static_model_t& model = m_gate_models[ *gates[ k ].model ];
                    model.m_colour = 0xFFFFFFFFu;
                    model.draw( sort, gates[ k ].matrix, p );
                }
            }
            if ( !p.m_reflecting )
                for ( retail_geom_t& g : m_retail_geoms )
                {
                    // 0x5903A0 per draw (the model is shared per asset here): the colour, the rejection scale and lighting.
                    g.model->m_colour = g.colour;
                    g.model->m_lod = g.rejection;
                    g.model->m_byte_1c = g.lighting;
                    g.model->draw( sort, g.matrix, p );
                }
            // 0x558AC0 / 0x558C00 after the walk: 0x5BBAA0. Ours, flagged: the level's "Foliage Tint" as loaded for the composer's +0xA8: whether it follows the blended settings is unread.
            const std::uint8_t tint[ 3 ] = { static_cast< std::uint8_t >( m_foliage_tint ), static_cast< std::uint8_t >( m_foliage_tint >> 8 ), static_cast< std::uint8_t >( m_foliage_tint >> 16 ) };
            m_foliage.flush( sort, tint );
            if ( !p.m_reflecting && c_engine::option( "no-pfx" ) == nullptr )   // VuPfxEntity's Reflect 0, the boats' 0x419CE0 draws nothing there
                m_pfx.submit( sort, *p.m_camera, m_retail->m_pfx_materials, m_retail->m_pfx_trail_material );
            if ( !p.m_reflecting )
                for ( const retail_corona_t& c : m_retail_coronas )
                    m_retail->corona_submit( sort, c.position, c.colour, c.size, c.rotation, c.amount, c.material );
        };
        if ( m_retail->pfx_programs( ) )
        {
            m_pfx.m_retail = [ this ]( const std::string& name ) { return m_retail->texture( 0u, name ); };
            m_retail->m_pfx_node = [ this ]( std::uint32_t node ) { return m_pfx.node_bytes( node ); };
            m_retail->m_pfx_assets = [ this ]( std::uint32_t node, std::uint32_t& colour, std::uint32_t& tile ) {
                const bool trail = *reinterpret_cast< const std::uint32_t* >( m_pfx.node_bytes( node ) ) == 0x00750294u;
                const c_effects::node_assets_t& a = trail ? m_pfx.node_assets( node, 0x68u, 0u ) : m_pfx.node_assets( node, 0x3Cu, 0x54u );
                colour = a.colour;
                tile = a.tile;
            };
        }
        else
            LOG_WARNING( "pfx: the renderers' programs did not load: quads and trails stay on the hand path" );
        m_pfx.m_geom_sink = [ this ]( const std::string& asset, const float* matrix, std::uint32_t colour, float rejection, std::uint8_t lighting ) {
            gfx_static_model_t*& model = m_retail_geom_models[ asset ];
            if ( model == nullptr )
            {
                const gfx_scene_view_t* v = m_retail->model( asset );
                if ( v == nullptr )
                    return false;
                m_retail_geom_store.emplace_back( );
                model = &m_retail_geom_store.back( );
                gfx_scene_view_attach( *model, *v );
            }
            retail_geom_t g;
            g.model = model;
            std::memcpy( g.matrix, matrix, 64 );
            g.colour = colour;
            g.rejection = rejection;
            g.lighting = lighting;
            m_retail_geoms.push_back( g );
            return true;
        };
        m_coronas.m_sink = [ this ]( const float* position, std::uint32_t colour, float size, float rotation, float amount, const std::string& texture ) {
            const std::uint32_t material = m_retail->corona_material( texture );
            if ( material == 0u )
                return;
            retail_corona_t c;
            std::memcpy( c.position, position, 12 );
            c.colour = colour;
            c.size = size;
            c.rotation = rotation;
            c.amount = amount;
            c.material = material;
            m_retail_coronas.push_back( c );
        };
        c_engine::stage_pass( &gfx_retail_t::engine_stage, m_retail.get( ) );
        m_retail->m_water_mirror = &m_stage.m_mirror;
    }
    const track_manager_t* track( ) const
    {
        return m_track_built ? &m_track : nullptr;
    }
    void scene_frame( float dt )
    {
        c_engine::display( m_race.world.display_w, m_race.world.display_h );   // g 0x75907C vt+0x40 is live: a resize lands at the top of a frame
        {
            static std::int32_t said_w = 0, said_h = 0;   // ours: every size the display takes, once
            if ( m_race.world.display_w != said_w || m_race.world.display_h != said_h )
            {
                said_w = m_race.world.display_w;
                said_h = m_race.world.display_h;
                LOG_INFO( "display: %dx%d (aspect %.3f)", said_w, said_h, said_h > 0 ? static_cast< float >( said_w ) / static_cast< float >( said_h ) : 0.0f );
            }
        }
        boxes_tick( dt );
        // A race from the menus: VuActionGameMode's LoadingScreen before LoadLevel (front.hxx action_start). Slot 4 alone: the level is not there yet.
        if ( m_action && m_action_level )
        {
            m_action->tick( dt );
            if ( std::string( m_action->state( ) ) == "LoadLevel" )
            {
                m_action_level = nullptr;
                LOG_INFO( "action mode: LoadLevel done" );
            }
            return;
        }
        if ( m_title )   // the title sequence runs no scene: the mode manager's tick alone
        {
            m_modes.tick( dt );
            return;
        }
        if ( !m_loaded )
            return;

        // VuWater's tick: with a race running it is the race tick manager's "Water" phase handler (registered by
        // race_session_start - after Decision, where the hulls' wake update 0x417D80 writes VuWater, and before
        // DynamicsKick); without a race it runs here, once per frame, as before.
        m_race.world.water = &m_water;
        m_race.world.pfx = m_pfx.runtime( );
        m_race.world.pfx_manager = m_pfx.manager( );
        m_race.world.pfx_ops = m_pfx.manager_ops( );
        m_race.world.view = &m_water_view;
        m_race.world.water_tick = [ this ]( float step ) { water_frame( step ); };
        m_race.world.debris_model = [ this ]( const std::string& asset ) { return m_retail ? m_retail->model( asset ) : nullptr; };
        m_race.world.triggers = [ this ] { race_triggers( ); };
        m_race.world.prop_draw = [ this ]( const entity_t& owner ) { prop_draw( owner ); };
        m_race.world.prop_drawn = [ this ]( const entity_t& owner, bool on ) {
            for ( static_draw_item_t& item : m_static_draws )
                if ( item.owner == &owner )
                    item.off = !on;
        };
        m_race.world.fire = [ this ]( const entity_t& owner, const char* plug ) { fire( entity_path( owner ), plug ); };
        m_race.world.sound = &m_sound;
        m_race.world.message_box = [ this ]( const std::string& heading, const std::string& body, const std::string& text_a ) { return boxes_show( heading, body, text_a ); };
        m_race.world.vo = m_vo_ready ? &m_vo : nullptr;
        m_race.world.vo_hooks = m_vo_ready ? &m_vo_hooks : nullptr;
        m_race.world.prop_moved = [ this ]( const entity_t& owner ) { prop_moved( owner ); };
        m_race.world.attach_update = [ this ]( const entity_t& parent, const float* m, const float* l, const float* a ) { m_joints.parent_moved( parent, m, l, a ); };
        m_race.world.motion_release = [ this ]( const entity_t& e ) { return motion_release( e ); };
        if ( !m_race.active )
            water_frame( dt );

        // The race's ticks see the world's VuWater (g 0x759058) and the display; then the view: with a race
        // running (--boat / --skin) the viewport's camera (g 0x759060 +0x28, the Viewports tick 0x4AB0A0's copy
        // of the viewport boat's VuBoatCamera): its eye +0x00 and target +0x10. The renderer takes only eye /
        // target / far (c_engine::camera): the camera's own projection +0x30 / view +0x70 (fov, roll) are not
        // consumed - SUBSTITUTION, the renderer's. The far plane stays the gfx settings' (the camera's +0x17C is
        // boat +0x408, which the Build tick 0x41F330 fills). No race: dev_vantage's orbit / freecam (scaffold).
        // The game mode manager's Decision tick: the action mode (world/action.hxx) when this race has one.
        if ( m_action )
            m_race.world.game_mode = [ this ]( float step ) {
                const std::string& next = m_action->tick( step );
                m_modes.m_next = next;   // 0x4CBFD0's tail; the change itself runs after the race's frame (it deletes the race)
                if ( m_action_reported != m_action->state( ) )
                {
                    m_action_reported = m_action->state( );
                    LOG_INFO( "action mode: %s (sync %d)%s%s", m_action_reported.c_str( ), m_race.dynamics ? m_race.dynamics->syncs : -1,
                              next.empty( ) ? "" : " - the next game mode: ", next.c_str( ) );
                }
            };
        else
            m_race.world.game_mode = nullptr;
        m_race.time_scale = m_benchmark.active ? 2.0f : 1.0f;   // ours: world/benchmark.hxx
        race_session_frame( m_race, dt );
        if ( m_benchmark.active && m_race.active )
            benchmark_frame( );
        if ( m_menu )
            m_modes.tick( dt );
        else if ( !m_modes.m_next.empty( ) )
        {
            m_modes.change( );
            return;
        }
        // Ours (a test driver): `--end-race N` ends the session after its frame N (session.hxx race_session_end: VuGame's
        // release and the bodies' dtors) - retail's action-mode exit is not reached by our flow.
        {
            static const char* end = c_engine::option( "end-race" );
            if ( end && end[ 0 ] && m_race.active && m_race.frames == std::atoi( end ) )
                race_session_end( m_race );
        }
        // Ours (a test driver): `--deliver "N|entity path|plug"` hands the race-side receivers (drive.hxx race_event_dispatch)
        // that input plug with an empty VuParams after the session's frame N - a plug the run's own graph does not reach.
        {
            static const char* deliver = c_engine::option( "deliver" );
            if ( deliver && deliver[ 0 ] && m_race.active )
            {
                const std::string d( deliver );
                const std::size_t a = d.find( '|' ), b = a == std::string::npos ? a : d.find( '|', a + 1 );
                if ( b != std::string::npos && m_race.frames == std::atoi( d.substr( 0, a ).c_str( ) ) )
                {
                    const bool taken = race_event_dispatch( m_race, d.substr( a + 1, b - a - 1 ), d.substr( b + 1 ), nullptr );
                    LOG_INFO( "--deliver %s: %s", deliver, taken ? "taken" : "no race-side receiver" );
                }
            }
        }
        // g_vufademanager's "Final" tick 0x4AEE50 (ui/flow.hxx ui_fade_t; delta = the tick manager's = dt): after the
        // frame's other phases. Its two broadcasts (OnFadeOutComplete / OnFadeInComplete) reach no subscriber here.
        if ( m_action )
            m_fade.tick( dt, nullptr );
        // Dev trace (--verbose, ours): the event census at the session's milestone frames - the logic handlers run
        // and every plug fire that reached no handler, by class . plug.
        if ( g_verbose && m_race.active && ( m_race.frames == 960 || m_race.frames == 1920 || m_race.frames == 3840 || m_race.frames == 7680 ) )
        {
            std::string by;
            for ( const auto& u : m_unhandled_by )
                by += ( by.empty( ) ? "" : ", " ) + u.first + " x" + std::to_string( u.second );
            LOG_VERBOSE( "event census: frame %d: %d delivered (%d logic handlers), %d unhandled: %s", m_race.frames, m_fired, m_logic_fired,
                         m_unhandled_events, by.c_str( ) );
        }
        if ( m_race.active && m_race.viewport_set )
        {
            std::memcpy( m_eye, m_race.viewport_camera + 0x00, sizeof( m_eye ) );
            std::memcpy( m_target, m_race.viewport_camera + 0x10, sizeof( m_target ) );
            // The boat camera's far plane (+0x17C, from boat +0x408: 0x52F690's blend of the global and zone settings,
            // VuBoatCamera_tick 0x409900 -> 0x50BBE0), as the front end's below.
            std::memcpy( &m_far, m_race.viewport_camera + 0x17C, sizeof( m_far ) );
            if ( !( m_far > 0.0f ) )
                m_far = m_authored_far;   // ours: the camera has not ticked yet
            camera_lens( m_race.viewport_camera );
        }
        else if ( m_background.rig )
        {
            // --front-end: VuBackground's Decision tick 0x4BE1A0 (world/background.hxx), then the view from the
            // camera it publishes at g 0x758FB8 +0x2C0 (the rig's +0xC): eye +0, target +0x10, far +0x17C. The
            // renderer takes eye / target / far only (as for the race's viewport camera - SUBSTITUTION, the renderer's).
            background_tick( m_background, dt, m_background_env );
            const std::uint8_t* cam = m_background.rig->camera( );
            std::memcpy( m_eye, cam + 0x00, sizeof( m_eye ) );
            std::memcpy( m_target, cam + 0x10, sizeof( m_target ) );
            std::memcpy( &m_far, cam + 0x17C, sizeof( m_far ) );
            camera_lens( cam );
        }
        else
        {
            m_lens_tan = std::tan( 1.05f * 0.5f );
            m_lens_near = 0.5f;
            c_engine::lens( 0.0f, 0.5f );
            dev_vantage( dt );
        }
        // Ours (a test driver): --look "ex ey ez tx ty tz" pins the view, to put a still on a chosen thing.
        if ( const char* look = c_engine::option( "look" ) )
        {
            float v[ 6 ] = { };
            std::istringstream in( look );
            for ( float& x : v )
                in >> x;
            std::memcpy( m_eye, v, sizeof( m_eye ) );
            std::memcpy( m_target, v + 3, sizeof( m_target ) );
        }
        scene_frame_rest( dt );
    }
    // VuWater's tick 0x529E30 on the built water (surface.hxx water_built_tick), then the query's view rebuilt
    // (the view is how the recreated queries read VuWater: rebuilt after each tick and at the race's start).
    // The expire hook is VuPointWaveEntity's OnExpired 0x5D4B60: the wave half (water_point_wave_expired),
    // then the entity's "OnExpired" plug through the event graph (the entity's +0xA0 = 0 is not modelled - no
    // reader of it is recreated). The ocean field rebuild and the render kick have no hook: counted.
    void water_frame( float dt )
    {
        const spikes::scope_t spike( spikes::k_water_tick );
        const double ocean_start = trace::now( );
        water_built_hooks_t hooks{};
        hooks.user = this;
        hooks.expire = []( void* user, water_built_t& b, int wave )
        {
            c_world& self = *static_cast< c_world* >( user );
            water_point_wave_expired( b, wave );
            const auto owner = self.m_wave_owner.find( wave );
            if ( owner == self.m_wave_owner.end( ) )
                return;
            const std::string entity = owner->second;
            self.m_wave_owner.erase( owner );
            self.fire( entity, "OnExpired" );
        };
        const int missing = water_built_tick( m_water, dt, hooks );
        if ( missing > 0 && m_water_missing == 0 )
            LOG_WARNING( "water tick: %d unrecreated paths reached with no hook (the ocean field rebuild / render kick)", missing );
        m_water_missing += missing;
        water_view_build( m_water, m_water_view );
        trace::frame( ).ocean += trace::now( ) - ocean_start;
    }
    // In a race, the dt retail's g_vutickmanagerimpl 0x759008 hands the phase's handlers (0 while paused, the race's
    // time scale, the previous frame's for a flagged phase): VuWaterTexture (ctor 0x607720) "Build", VuGfxSort
    // (0x53A0C0) / VuDelayEntity (0x5DFAF0) "Decision", VuMotionEntity (0x61A420) "Motion", VuAnimatedPropEntity
    // (0x5ECA60) "Anim", VuCoronaEntity "Corona", VuPfxImpl (0x51E390) / VuPfxManager (0x52B7B0) "Final". Out of a
    // race, the frame's. SUBSTITUTION (flagged): these systems still run here, after the race's tick, not inside it.
    float phase_dt( float dt, const char* phase )
    {
        if ( !m_race.active )
            return dt;
        const float d = tick_phase_dt( m_race.ticks, phase );
        return d < 0.0f ? dt : d;
    }
    void scene_frame_rest( float dt )
    {
        race_draw( );
        water_draw( phase_dt( dt, "Build" ), phase_dt( dt, "Decision" ) );
        // The crossing test wants the position of whatever the plane's Trigger
        // Type accepts. With no boat in the scene the dev vantage stands in,
        // so flying the orbit through a plane still exercises the real test.
        // In a race the crossings are the Triggers tick's (race_triggers, on the boats' instigators); the probe is ours.
        if ( !m_race.active )
            m_triggers.update( m_target, [ this ]( const std::string& path, const std::string& plug ) { fire( path, plug ); } );
        update_delays( phase_dt( dt, "Decision" ) );
        update_rotators( phase_dt( dt, "Motion" ) );

        const double props_start = trace::now( );
        {
            const spikes::scope_t spike( spikes::k_skin );
            skin_props( phase_dt( dt, "Anim" ) );
            animated_attach_tick( );
        }
        trace::frame( ).props += trace::now( ) - props_start;

        const double pfx_start = trace::now( );
        // --no-pfx (diagnostic, ours): no pfx tick and no pfx draw - the A/B for a change that moves only the pfx.
        if ( c_engine::option( "no-pfx" ) == nullptr )
        {
            {
                const spikes::scope_t spike( spikes::k_pfx_tick );
                m_pfx.frame( phase_dt( dt, "Final" ), m_eye );
            }
            const spikes::scope_t spike( spikes::k_pfx_emit );
            m_retail_geoms.clear( );
            race_session_pfx_draw( m_race, m_race_pfx_draw );
            m_pfx.draw( m_eye, m_target, [ this ]( const std::string& path ) { return texture_for( path ); },
                [ this ]( const std::string& path ) -> const std::vector< pfx_part_t >& { return pfx_parts( path ); }, &m_race_pfx_draw );
        }
        else
        {
            c_engine::drop( 11 );
            c_engine::drop( 14 );
        }
        const spikes::scope_t spike( spikes::k_corona );
        m_coronas.tick( phase_dt( dt, "Corona" ) );
        // VuCoronaEntity's occlusion 0x61D000, the race's collision world. SUBSTITUTION: the triangle's material byte +0x29 (0x5E7650) is not loaded: every triangle stops the ray. No world (the front end): visible.
        if ( m_race.active && m_race.dynamics )
        {
            gfx_corona_collision_ray_t ray;
            ray.m_world = &m_race.dynamics->collision;
            ray.m_image = []( void*, const collision_object_t& o ) { return reinterpret_cast< const std::uint8_t* >( o.body.object ); };
            ray.m_surface = []( void*, const collision_object_t&, int ) { return -1; };
            m_coronas.occlusion( m_eye, [ & ]( const float* from, const float* to ) { return static_cast< gfx_corona_entity_ray_t& >( ray ).blocked( from, to, 0xFFFFFFFFu ); } );
        }
        if ( m_retail )
            if ( m_retail->m_projection[ 0 ] != 0.0f )
                m_coronas.projection( m_retail->m_projection[ 0 ], m_retail->m_projection[ 5 ] );
        m_retail_coronas.clear( );
        m_coronas.draw( m_eye, m_target, [ this ]( const std::string& path ) { return texture_for( path ); } );
        trace::frame( ).pfx += trace::now( ) - pfx_start;
    }

private:
    bool m_opened = false;
    int m_load_settle = 0;
    bool m_load_race = false;
    double m_load_start = 0.0;
    bool m_loaded = false;
    // Set when the walk found a real VuSetFrontEndCameraEntity. A race project
    // does not author one, but a screen project does, and an authored vantage
    // always beats the scaffold orbit.
    bool m_authored_camera = false;
    bool m_vantage_ready = false;
    // VuGlobalGfxSettingsEntity's "Camera Far Plane", or its ctor default.
    float m_authored_far = 500.0f;
    float m_centre[ 3 ]{};
    float m_radius = 64.0f;
    // The free camera's state (dev_freecam - scaffold).
    bool m_freecam = false;
    bool m_freecam_init = false;
    bool m_freecam_toggle_held = false;
    bool m_freecam_looking = false;
    float m_yaw = 0.0f;
    float m_pitch = 0.0f;
#if defined( _WIN32 )
    POINT m_freecam_cursor{};
#endif
    float m_orbit = 0.0f;

    c_archive m_archive{};
    // The world's VuPfx (world/effects.hxx: the verified runtime; the old c_pfx simulation is gone).
    c_effects m_pfx{};
    std::vector< std::uint32_t > m_race_pfx_draw;   // this frame's boat systems (race_session_pfx_draw)
    fleet_random_t m_vurandom{};   // VuRandom 0x736810 (seed_random)
    c_corona_entity m_coronas{};
    std::map< std::string, std::vector< cached_part_t > > m_models;
    std::map< std::string, std::vector< pfx_part_t > > m_pfx_models;
    std::map< std::string, std::vector< model_bone_t > > m_skeletons;
    std::map< std::string, c_clip > m_clips;

    // Bind-pose mesh kept for skinned hulls. The cached geometry is shared
    // between every instance of a model, so skinning writes into a per-rider
    // clone and needs the untouched bind vertices to transform from.
    std::map< std::string, skinned_mesh_t > m_skinned;
    std::vector< rotator_t > m_rotators;
    // Every entity's placed world matrix, by path - what an attach's "Parent"
    // ref resolves onto.
    std::map< std::string, std::array< float, 16 > > m_entity_world;
    // Every tree entity's transform world (scale kept out), by path - what an
    // attach's "Parent" ref seats its child on (VuOffsetAttachComponent_update
    // 0x5af900 composes onto the parent's transform world). m_entity_world above
    // (the old walk's, scale baked) now only feeds the dev vantage scaffold.
    // The template instance override map in scope for the current child loop,
    // and the single override handed to the next visit().
    const value_t* m_child_overrides = nullptr;
    const value_t* m_pending_override = nullptr;
    int m_overrides_seen = 0;
    int m_overrides_placed = 0;
    std::map< std::string, int > m_override_components;
    std::map< std::string, int > m_type_census;
    std::map< std::string, std::set< std::string > > m_authored_keys;
    std::map< std::string, std::string > m_entity_type;
    std::map< std::string, int > m_textures;
    std::map< std::string, int > m_cubes;
    // Every placement shaded with a cube (models.hxx), by its authored cube name: an asset substitution re-shades them.
    struct shaded_t
    {
        int handle = -1;
        std::string cube;
        float specular[ 3 ]{};
        float diffuse[ 3 ]{};
        float specular_amount = 0.0f;
        float environment_amount = 0.0f;
    };
    std::vector< shaded_t > m_shaded;
    // The asset factory's identity of an asset (doesAssetExist / createAsset - the asset manager's, a hook): one object
    // per "Type/Name" that exists in the pack.
    std::set< std::string > m_asset_objects;
    std::string m_sky;
    float m_eye[ 3 ]{};
    float m_target[ 3 ]{};
    float m_far = 800.0f;
    std::unique_ptr< gfx_sorted_t > m_sorted;   // the render seam (world/sorted.hxx)
    // VuFoliageManager and the level's VuFoliageEntity (models.hxx foliage_build, drawn by stage.hxx).
    foliage_manager_t m_foliage;
    std::vector< foliage_entity_t > m_foliage_entities;
    std::uint32_t m_foliage_tint = 0xFFFFFFFFu;

    // VuWaterTextureSettingsEntity_ctor @0x5d2bd0, read in property order:
    // Gravity 9.801, WorldSize 10, WindSpeed 10, DirectionalPower 0,
    // SuppressionWaveLength 0, HeightFactor 1, TimeFactor 1,
    // NormalTextureScale 0.5 (the defaults; Hydroelectric authors none).
    // The water renderer's texture settings (VuWater +0x1C -> [0] +4 .. +0x23): VuWaterTextureSettingsEntity's Trigger
    // 0x5D2B00 copies the entity's +0x60 .. +0x7F there (the eight floats above, in that order). The renderer (the
    // platform's): water_stage_frame hands them over. `m_water_texture_set` = a Trigger has written them.
    std::uint32_t m_water_texture[ 8 ]{};
    bool m_water_texture_set = false;
    std::map< std::string, value_t > m_templates;
    // The project's entity tree as retail's VuProject::load builds it.
    std::unique_ptr< entity_t > m_tree;
    // VuWater as the level builds it from the tree (water agent's surface.hxx
    // water_build_world); hold is what water_best_wake takes. Not rendered yet.
    water_built_t m_water;
    // Each emitted point wave's entity (by wave index), for the tick's expire hook.
    std::map< int, std::string > m_wave_owner;
    // The built water's tick paths reached with no hook to answer them (water_built_tick's return), summed.
    int m_water_missing = 0;
    // The query's view of m_water (kernel.hxx water_view_build) - water_view_kernel with &m_water_view as its user
    // is the water kernel the boat's tick takes (boat tick.hxx / fluid.hxx). Not consumed yet: the boat tick is
    // not wired into c_world.
    water_view_t m_water_view;
    // VuTrackManagerImpl as the race builds it from m_tree's AI waypoints (race.hxx / boat track.hxx); the AI
    // fleet and the boats are not composed (race.hxx: GameData's "Boats" is the front end's, not recreated).
    track_manager_t m_track{};
    bool m_track_built = false;
    // The race (world/session.hxx) and the databases it reads, as parsed documents.
    race_session_t m_race{};
    bool m_defer_project_initialized = false, m_project_initialized = false;
    value_t m_boat_db, m_track_db, m_constant_db, m_skin_db;
    // The water renderer (world/grid.hxx): its templates and this frame's records; m_stage draws them (world/waterpass.hxx).
    water_grid_t m_grid{};
    water_grid_frame_t m_grid_frame{};
    water_stage_t m_stage{};
    water_reflection_plane_t m_reflection_plane{};
    float m_lens_tan = 0.0f, m_lens_near = 0.5f;   // the frame camera's vertical half tangent, +0x178
    void camera_lens( const std::uint8_t* camera )
    {
        std::memcpy( &m_lens_near, camera + 0x178, 4 );
        float t, aspect;   // +0x180 is the horizontal half tangent (0x4D2C60 widened the vertical fov by the aspect)
        std::memcpy( &t, camera + 0x180, 4 );
        std::memcpy( &aspect, camera + 0x174, 4 );
        m_lens_tan = t / aspect;
        c_engine::lens( m_lens_tan, m_lens_near );
    }
    bool m_stage_attached = false, m_stage_bound = false;
    std::unique_ptr< gfx_retail_t > m_retail;
    std::map< std::string, gfx_light_t* > m_light_of;   // VuDynamicLightEntity by path, for TurnOn / TurnOff
    struct retail_corona_t
    {
        float position[ 3 ];
        std::uint32_t colour;
        float size, rotation, amount;
        std::uint32_t material;
    };
    std::vector< retail_corona_t > m_retail_coronas;
    std::vector< std::unique_ptr< gfx_retail_boat_t > > m_retail_boats;
    // The front end's dock and poster (world/dock.hxx).
    float m_dock_spot[ 3 ] = { };           // VuDockedBoatEntity +0x5C +0x60 +0x64
    entity_t* m_poster_entity = nullptr;
    gfx_static_model_t m_poster_model{ };
    std::map< std::string, gfx_static_model_t > m_gate_models;   // the slalom gates' instances, by asset (ours: one per asset)
    float m_poster_matrix[ 16 ] = { };
    std::uint32_t m_poster_colour = 0xFFFFFFFFu;
    bool m_poster_on = false;
    static void dock_tick( void* user, float dt );
    bool dock_make( const value_t& document );
    docked_hooks_t dock_hooks( );
    void dock_start( );
    bool menu_dock( std::uint32_t hash, const ui_params_t& p );
    void poster_reload( );
    void menu_trophy_model( int id, const entity_t& e, const char* model );
    void menu_trophy_draw( gfx_sort_t& sort, const gfx_draw_params_t& p );
    void menu_board_frame( ui_frame_inputs_t& in, c_ui_binding& binding, const ui_screen_env_t& env );
    ui_mini_board_hooks_t m_menu_board;       // the leaderboard manager's answers in the front end (world/menu.hxx)
    std::int32_t m_menu_board_score = 0;
    bool m_menu_board_row = false;
    // VuPfxGeomPattern's particles this frame: 0x5903A0's tail, the model's draw 0x520130 at the particle's matrix and colour.
    struct retail_geom_t
    {
        gfx_static_model_t* model = nullptr;
        float matrix[ 16 ]{};
        std::uint32_t colour = 0;
        float rejection = 1.0f;     // the node's +0x54 into the instance's +0x14 (0x58FE60)
        std::uint8_t lighting = 0;  // the node's +0x58 into the instance's +0x1C (0x5903A0)
    };
    std::vector< retail_geom_t > m_retail_geoms;
    std::map< std::string, gfx_static_model_t* > m_retail_geom_models;
    std::deque< gfx_static_model_t > m_retail_geom_store;
    std::uint32_t m_gfx_record[ 22 ] = { };   // the settings entity applied at load, its +0x70 record (0x41B400's order)
    // Loaded VuTimedEventAssets, keyed by asset name. A control points into
    // this, so entries are only ever added.
    std::map< std::string, std::vector< timed_event_t > > m_timed;
    std::set< std::string > m_stack;

    // One Vu3dDrawStaticModelComponent: its loaded properties, its world aabb (+0x24 / +0x34, 0x531D10 at load from
    // the LOD 0 instance's scene aabb and the draw matrix +0x13C), and the placements of its model instances (+0xBC
    // LOD 0 / +0xDC LOD 1 / +0xFC LOD 2; the reflection model +0x11C is not placed - our renderer has no pass that
    // selects it). update_static_draws shows the one static_model_select (0x5B0730) picks each frame.
    struct static_draw_item_t
    {
        model_draw_t draw{};
        float aabb[ 8 ]{};
        // The owner: its Build tick re-hands the draw matrix (a dynamic prop's 0x546130).
        const entity_t* owner = nullptr;
        bool off = false;   // the component off the 3D draw manager (its +0x1E cleared: a hide 0x545F20)
        std::unique_ptr< gfx_static_component_t > retail;   // its instances over stage.hxx's models
    };

    // One Vu3dDrawAnimatedModelComponent instance. The clip and phase are
    // filled in by bind_animations() from the event graph, not from the
    // component, which names only the model.
    struct animated_t
    {
        entity_t* entity = nullptr;
        std::string asset;
        std::string path;
        std::string clip;
        model_draw_t draw{};                                // the component's properties, 0x61DB60's choice
        float aabb[ 8 ]{};                                  // its world aabb
        std::unique_ptr< gfx_animated_model_t > retail;     // the instance over stage.hxx's model
        std::string trigger;
        // "VuTimedEventAsset/<name>", empty when the driver names none.
        std::string timed;
        float world[ 16 ]{};
        float tint[ 3 ]{ 1.0f, 1.0f, 1.0f };
        float distance = 0.0f;
        float start = 0.0f;
        // Its own streamed clone and its own clock, so four pump pistons
        // sharing one model still animate out of step as authored.
        int geometry = -1;
        // Props on an OnGameStart trigger begin at load; the rest wait for
        // their event to arrive and sit at the bind pose until it does.
        bool playing = false;
        // Copied from the driving VuPlayAnimationEntity - the params its
        // onTriggerPlug @0x5f5e80 packs. One Shot is not among them.
        bool looping = true;
        float factor = 1.0f;
        // "Initially Visible" +0x7C (slot 6 0x5ECA60), then Show 0x5ECF90 / Hide 0x5ECFE0: the draw component on / off the draw manager.
        bool visible = true;
    };

    // A resolved VuPlayAnimationEntity, keyed by the path of the prop it
    // drives.
    struct play_t
    {
        std::string clip;
        std::string timed;
        std::string trigger;
        std::string path;
        float start = 0.0f;
        // Authored on VuPlayAnimationEntity and previously ignored, which
        // made every clip loop forever at full speed. The "Looping" key is
        // written only when it is FALSE - every entity carrying Looping 0 is
        // a one-shot event (the rockslide, the Pitts flyby, the hangglider
        // swoops) and every entity without the key is a continuous motion
        // (the pump, the spin, the helicopter hover, the glider cruise), so
        // the default is true. Two unrelated groupings agreeing.
        bool looping = true;
        bool one_shot = false;
        float factor = 1.0f;
        float blend = 0.0f;
        // The tokens its params carry (world/playback.hxx) and the ends of its "PlayAnimation" output.
        std::uint32_t clip_token = 0;
        std::uint32_t timed_token = 0;
        std::vector< std::string > props;
    };

    // VuOneShotFilterEntity: one byte of state, the flag at this+96.
    struct filter_t
    {
        bool fired = false;
    };

    // VuPlayAnimationEntity, keyed by its own path. "One Shot" is the byte at
    // +157 and `done` the latch at +168 that onTriggerPlug sets.
    struct action_t
    {
        bool one_shot = false;
        bool done = false;
    };

    // VuDelayEntity: the two authored floats and the two runtime fields the
    // constructor zeroes, in the same roles - pending at +104, remaining at
    // +108.
    struct delay_t
    {
        float delay = 1.0f;
        float window = 0.0f;
        bool pending = false;
        float remaining = 0.0f;
    };

    std::vector< animated_t > m_animated;
    std::vector< static_draw_item_t > m_static_draws;
    // Each VuStaticModelAsset's scene aabb (model_for, from load_model_scene), by asset name.
    std::map< std::string, std::array< float, 8 > > m_scene_aabbs;
    // m_play: the first sender of each prop, for the load's checks only. m_plays: every sender by its own path. A prop can have several
    // (Thor: idle, two swings); what it plays is what the sender of that PlayAnimation packed.
    std::map< std::string, play_t > m_play;
    std::map< std::string, play_t > m_plays;
    std::vector< std::string > m_play_tokens;
    c_trigger_set m_triggers;
    c_light_rig m_rig;
    std::map< std::string, filter_t > m_filters;
    std::map< std::string, action_t > m_actions;
    std::map< std::string, delay_t > m_delays;
    std::map< std::string, front_end_camera_t > m_front_end;
    // update_delay: graph.hxx
    void update_delay( const std::string& path, delay_t& wait, float dt );

    // Every VuGenericEventEntity's Event Name, which is the whole bus.
    std::map< std::string, std::string > m_events;
    std::vector< std::string > m_initialized;
    // VuRaceGame's three HUD projects (+0x738 / +0x73C / +0x740; 0x4B4360 in its ctor 0x489030), loaded as data: their trees,
    // their graph merged into m_graph under the prefix "<project>:", their OnProjectInitialized nodes, whether their
    // gameInitialize ran (root +0x14 bit 2); the HUDs' VuMultiDelayEntity clocks (by prefixed path) and VuStartLightsOutAction nodes.
    struct hud_project_t
    {
        std::string name;
        std::unique_ptr< entity_t > tree;
        std::vector< std::string > initialized;
        std::vector< std::string > delays;
        bool live = false;
        // The UI agent's driver (core/ui overlay.hxx): the same project loaded through the UI's scripted world; when it
        // loads, ITS graph runs the HUD (the project's edges are then not merged into m_graph).
        std::unique_ptr< entity_t > ui_tree;
        std::unique_ptr< c_ui_race_hud > ui;
        std::map< const entity_t*, std::string > ui_trail;   // a UI-tree entity -> its path below the root
        std::vector< ui_hud_boat_t > boats;                  // ui_hud_env_fill's storage
    };
    hud_project_t m_huds[ 3 ];
#if HYDRO_UI_PASS
    std::unique_ptr< gfx_ui_pass_t > m_ui_pass;   // world/hudpass.hxx
    int m_hud_unrecreated = 0;
    ui_frame_inputs_t ui_inputs( );
    ui_screen_env_t ui_screen_environment( );
    value_t m_font_db;
    bool m_font_db_ready = false;
#endif
    void hud_env( hud_project_t& h );   // huds.hxx: ui_hud_env_fill before a HUD call
    struct multi_delay_node_t
    {
        multi_delay_t state;
        c_world* world = nullptr;
        std::string path;
        bool registered = false;
    };
    std::map< std::string, multi_delay_node_t > m_multi_delays;
    std::set< std::string > m_start_lights;
    std::set< std::string > m_ifs;
    c_joints m_joints;
    // An animated prop: its VuAnimatedModelInstance (+0x64 +0x68), VuAnimatedSkeleton (+0x100) with the controls 0x5ECB60 built, on
    // world/skeleton.hxx, the fade +0x7E / +0x80. owned holds every control until the tick after it left the skeleton: retail's
    // refcount can free one inside its own AnimDone (OnAnimDone -> PlayAnimation -> 0x517440), the walk does not read it after that.
    struct prop_skel_t
    {
        skel_model_t model;
        std::map< std::string, std::unique_ptr< skel_animation_t > > clips;
        skel_animated_t animated;
        std::vector< std::unique_ptr< skel_control_t > > owned;
        prop_blend_t blend;
    };
    std::map< entity_t*, std::unique_ptr< prop_skel_t > > m_prop_skels;
    const skel_animation_t* prop_clip( prop_skel_t& s, const std::string& name );
    bool prop_play_plug( animated_t& item, const std::uint8_t* params );
    bool prop_tick( const animated_t& item, float dt );
    const std::vector< float >* prop_palette( const animated_t& item );
    int m_motion_unknown = 0;   // a motion child's IF slot 0 not read
    std::set< const entity_t* > m_motion_unread;
    std::map< const entity_t*, int > m_wake_of;   // VuWakeWaveEntity +0x98: its wake in m_water, -1 none
    // (entity, refName) -> the full path the ref points at.
    std::map< std::pair< std::string, std::string >, std::string > m_refs;
    std::map< std::string, bool > m_booleans;
    // The crossing sphere's radius. Retail's comes from
    // VuInstigatorComponent+36 via _register @0x531e10 and is written by boat
    // code at 0x41da90 / 0x421670 that has not been read; see gate_distance.
    float m_probe_radius = 0.0f;
    // Every plug's resolved links: (entity, plug) -> its +0x50 list in link order,
    // each end by path - from the retail tree (load_entity_tree), walked by fire().
    std::map< std::pair< std::string, std::string >, std::vector< edge_t > > m_graph;
    // Every VuPointWaveEntity by path, from the tree: the transform's +0x80 .. +0x8F (world position, 4 words) and
    // the entity's +0x80 .. +0x9B (point_wave_properties_t, 7 words) - VuPointWaveEntity_tick 0x5D4C50's descriptor.
    struct point_wave_source_t
    {
        std::uint32_t position[ 4 ];
        std::uint32_t properties[ 7 ];
    };
    std::map< std::string, point_wave_source_t > m_point_waves;
    // Events delivered to node kinds that are not built yet. Counted rather
    // than guessed at, so the size of the remaining graph stays visible.
    int m_unhandled_events = 0;
    // The same, per "class . plug" (the census a run logs at the end of the race).
    std::map< std::string, int > m_unhandled_by;
    // The engine's logic entities (world/logic.hxx) by path: their tree state (race.hxx logic_state_t), dispatched
    // by graph.hxx; m_logic_fired counts their handlers run.
    std::map< std::string, entity_t* > m_logic;
    std::map< std::string, std::uint32_t > m_static_pfx;   // VuStaticPfxEntity path -> its +0x94 instance (0: none)
    std::map< std::string, entity_t* > m_entities;   // every tree entity by its graph path
    light_manager_t m_lights;                        // g_vulightmanager 0x759094's +0xCC .. +0xF8 (world/settings.hxx)
    // The audio platform: FMOD's event system and mixer recreated (core/audio), FMOD's imports answered by it.
    audio::vuaudio_t m_audio;
    bool m_audio_ready = false;
    bool m_audio_listener_set = false;   // the race's Viewports tick set it this frame
    float m_audio_log = 0.0f;
    sound_hooks_t m_sound = make_sound_hooks( this );
    int m_sound_calls[ 6 ] = { };   // getEvent, setCallback, stop, start, set3DAttributes, setWorldTransform
    static sound_hooks_t make_sound_hooks( c_world* self )
    {
        sound_hooks_t h;
        h.user = self;
        h.get_event = []( void* u, const char* name, std::uint32_t, std::uint32_t* ev, const void* ) {
            c_world& w = *static_cast< c_world* >( u );
            ++w.m_sound_calls[ 0 ];
            w.audio_init( );
            return w.m_audio.events.get_event( name, ev );
        };
        h.set_callback = []( void* u, std::uint32_t ev, std::uint32_t callback, const void* holder ) {
            c_world& w = *static_cast< c_world* >( u );
            ++w.m_sound_calls[ 1 ];
            w.m_audio.events.set_callback( ev, callback, reinterpret_cast< std::uintptr_t >( holder ) );
        };
        h.stop = []( void* u, std::uint32_t ev, bool immediate ) {
            c_world& w = *static_cast< c_world* >( u );
            ++w.m_sound_calls[ 2 ];
            w.m_audio.events.stop( ev, immediate );
        };
        h.start = []( void* u, std::uint32_t ev ) {
            c_world& w = *static_cast< c_world* >( u );
            ++w.m_sound_calls[ 3 ];
            w.m_audio.events.start( ev );
        };
        h.attributes = []( void* u, std::uint32_t ev, const float* position, const float* velocity, const float* ) {
            c_world& w = *static_cast< c_world* >( u );
            ++w.m_sound_calls[ 4 ];
            w.m_audio.events.attributes( ev, position, velocity );
        };
        h.get_parameter = []( void* u, std::uint32_t ev, const char* name, std::uint32_t* parameter ) {
            return static_cast< c_world* >( u )->m_audio.events.get_parameter( ev, name, parameter );
        };
        h.set_value = []( void* u, std::uint32_t parameter, float value ) {
            static_cast< c_world* >( u )->m_audio.events.set_value( parameter, value );
        };
        h.get_group = []( void* u, const char* path, std::uint32_t* group ) {
            c_world& w = *static_cast< c_world* >( u );
            w.audio_init( );
            return w.m_audio.events.get_group( path, group );
        };
        h.listener = []( void* u, const float* position, const float* velocity, const float* forward, const float* up ) {
            c_world& w = *static_cast< c_world* >( u );
            w.audio_init( );
            w.m_audio.events.listener( position, velocity, forward, up );
            w.m_audio_listener_set = true;
        };
        h.release_held = []( void* u ) { static_cast< c_world* >( u )->audio_race_release( ); };
        h.reverb_create = []( void* u ) { c_world& w = *static_cast< c_world* >( u ); w.audio_init( ); return w.m_audio.events.reverb_create( ); };
        h.reverb_set = []( void* u, std::uint32_t r, const float* pos, float mn, float mx, const char* preset ) {
            c_world& w = *static_cast< c_world* >( u );
            w.m_audio.events.reverb_attributes( r, pos, mn, mx );
            audio::reverb_props_t p;   // FMOD_PRESET_OFF unless the name is found
            w.m_audio.events.reverb_preset( preset, p );
            w.m_audio.events.reverb_properties( r, p );
        };
        h.reverb_active = []( void* u, std::uint32_t r, bool on ) { static_cast< c_world* >( u )->m_audio.events.reverb_active( r, on ); };
        h.reverb_release = []( void* u, std::uint32_t r ) { static_cast< c_world* >( u )->m_audio.events.reverb_release( r ); };
        h.reverb_ambient = []( void* u, const char* preset ) {
            c_world& w = *static_cast< c_world* >( u );
            w.audio_init( );
            audio::reverb_props_t p;
            if ( preset ) w.m_audio.events.reverb_preset( preset, p );
            w.m_audio.events.reverb_ambient( p );
        };
        h.group_event = []( void* u, std::uint32_t group, const char* name, std::uint32_t* ev ) {
            c_world& w = *static_cast< c_world* >( u );
            ++w.m_sound_calls[ 0 ];
            return w.m_audio.events.group_event( group, name, ev );
        };
        return h;
    }
    // MSVCR110's rand (the CRT's published LCG, see m_crt_rand): the game's and fmod_event's draws share it.
    std::int32_t crt_rand( )
    {
        m_crt_rand = m_crt_rand * 214013u + 2531011u;
        return static_cast< std::int32_t >( ( m_crt_rand >> 16 ) & 0x7FFFu );
    }
    // Once, on the first audio call: the event system reads the pack, draws from the CRT rand, and calls back into
    // the game's two FMOD event callbacks; the output device opens (--no-audio keeps it closed).
    void audio_init( )
    {
        if ( m_audio_ready )
            return;
        m_audio_ready = true;
        m_audio.events.mixer = &m_audio.mixer;
        m_audio.events.rand = [ this ]( ) { return crt_rand( ); };
        m_audio.events.read = [ this ]( const std::string& asset, std::vector< std::uint8_t >& out ) { return m_archive.read( asset.c_str( ), out ); };
        m_audio.events.call = [ this ]( std::uint32_t callback, std::uint32_t, int type, const char*, int* p2, std::uintptr_t userdata ) -> int {
            if ( callback == g_sound_event_callback && userdata )   // 0x50FBB0 (world/sound.hxx)
                return static_cast< int >( sound_event_callback( *reinterpret_cast< sound_event_t* >( userdata ), static_cast< std::uint32_t >( type ), m_sound ) );
            if ( callback == 0x4B8180u )                            // the voice-over callback (world/voice.hxx)
            {
                vo_ready( );
                return vo_event_callback( m_vo, type, p2, static_cast< std::int32_t >( userdata ), m_vo_hooks );
            }
            return 0;
        };
        if ( c_engine::option( "no-audio" ) == nullptr )
            m_audio.mixer.open( );
    }
    // Before the race session (its boats, emitters, holders) is thrown away: their events released as their destructors
    // would (events.hxx release_callbacks). Without it a finishing / stolen event's 0x50FBB0 wrote into freed memory.
    void audio_race_release( )
    {
        if ( !m_audio_ready )
            return;
        const int n = m_audio.events.release_callbacks( g_sound_event_callback );
        m_audio.events.reverb_release_all( );   // the level's VuAudioReverbEntity gameRelease 0x5F3120
        if ( n )
            LOG_INFO( "audio: %d held events released with the race", n );
    }
public:
    // After the scene's frame: the listener (the drawn camera), then VuAudio's update 0x4F9780.
    void audio_frame( float dt )
    {
        if ( !m_audio_ready )
            return;
        // In a race the Viewports tick 0x4AB0A0 sets the listener from the viewport camera (race_drive_viewports). Outside
        // one nothing retail sets it here: ours, the drawn camera stands in (the front end's sounds are 2D).
        if ( !m_audio_listener_set )
        {
            float f[ 3 ] = { m_target[ 0 ] - m_eye[ 0 ], m_target[ 1 ] - m_eye[ 1 ], m_target[ 2 ] - m_eye[ 2 ] };
            const float n = std::sqrt( f[ 0 ] * f[ 0 ] + f[ 1 ] * f[ 1 ] + f[ 2 ] * f[ 2 ] );
            if ( n > 1e-6f ) { f[ 0 ] /= n; f[ 1 ] /= n; f[ 2 ] /= n; }
            const float up[ 3 ] = { 0.0f, 0.0f, 1.0f };
            m_audio.events.listener( m_eye, nullptr, f, up );
        }
        m_audio_listener_set = false;
        // Ours (--verbose): the audio state every 5 s.
        m_audio_log += dt;
        if ( m_audio_log >= 5.0f )
        {
            m_audio_log = 0.0f;
            const auto& l = m_audio.events.listener( );
            LOG_VERBOSE( "audio: listener %.1f %.1f %.1f fwd %.2f %.2f %.2f, %d events playing, music voice %u gain %.3f (channel %.3f x category %.3f)",
                         l.pos[ 0 ], l.pos[ 1 ], l.pos[ 2 ], l.forward[ 0 ], l.forward[ 1 ], l.forward[ 2 ], m_audio.events.playing_count( ),
                         m_audio.music_voice, m_audio.music_channel * m_audio.events.category_gain( "music" ), m_audio.music_channel,
                         m_audio.events.category_gain( "music" ) );
            LOG_VERBOSE( "audio: loudest channels:%s", m_audio.events.loudest( 12 ).c_str( ) );
        }
        if ( m_action )
            m_action->music_state( m_audio.music_voice != 0, m_audio.music_volume );
        m_audio.update( dt );
    }
private:
    std::unique_ptr< c_action_mode > m_action;   // the game mode manager's current mode in a front-end race (world/action.hxx)
    action_fade_t m_fade;                        // g_vufademanager 0x758FC4
    std::function< void( ) > m_action_level;     // LoadLevel's enter while load_scene runs
    std::string m_action_reported;
    background_t m_background;           // g 0x758FF0 +0x44 (world/background.hxx; --front-end)
    camera_env_t m_background_env;       // the rig's display / VerticalFOV
    int m_logic_fired = 0;
    // Their game environment: the gameutil +0x50 root (load_scene's), no SKU (the asset manager's vt+0x7C: a platform
    // answer, not supplied) and no entity repository (find / word: not wired) - those filters count unrecreated.
    value_t m_game_util;
    // VuVoiceOverManagerImpl g 0x758FEC (world/voice.hxx): one for the program, loaded once (vo_ready); m_crt_rand the
    // CRT rand's _holdrand. SUBSTITUTION: rand (MSVCR110 0x64C1F8) is the VC CRT's published LCG (x 214013 + 2531011,
    // bits 16..30); retail imports no srand, so the seed is the CRT's 1, and the VO shuffle 0x4B8F90 is rand's only
    // caller in the image (one call site, 0x4B8FC6), so the sequence is the one retail draws.
    vo_manager_t m_vo;
    vo_hooks_t m_vo_hooks;
    std::uint32_t m_crt_rand = 1u;
    bool m_vo_ready = false;
    value_t m_vo_db;
    int m_vo_subtitles = 0, m_vo_ducks = 0;
    void vo_ready( )
    {
        if ( m_vo_ready )
            return;
        m_vo_ready = true;
        m_vo_hooks.rand = [ this ]( ) -> std::int32_t { return crt_rand( ); };
        m_vo_hooks.get_event = [ this ]( const std::string& name, std::uint32_t& event ) {
            return m_sound.get_event ? m_sound.get_event( m_sound.user, name.c_str( ), 1u, &event, nullptr ) : 1;
        };
        // setCallback( event, 0x4B8180, userdata = the waveform ): its SOUNDDEF_SELECTINDEX answers that waveform.
        m_vo_hooks.set_callback = [ this ]( std::uint32_t event, std::int32_t wave ) {
            m_audio.events.set_callback( event, 0x4B8180u, static_cast< std::uintptr_t >( static_cast< std::uint32_t >( wave ) ) );
        };
        m_vo_hooks.start = [ this ]( std::uint32_t event ) {
            if ( m_sound.start )
                m_sound.start( m_sound.user, event );
        };
        // The subtitle manager g 0x758FE4 vt+0x1C and the ducking 0x4F94B0 / 0x4F95B0 (the audio platform): hooks, counted.
        m_vo_hooks.subtitle = [ this ]( const char* text ) {
            if ( m_vo_subtitles++ == 0 )
                LOG_WARNING( "voice over: the subtitle manager g 0x758FE4 vt+0x1C('%s') - not recreated (counted)", text );
        };
        m_vo_hooks.duck = [ this ]( const std::string& category, float volume, float time ) -> std::uint32_t { ++m_vo_ducks; return m_audio.duck( category, volume, time ); };
        m_vo_hooks.unduck = [ this ]( std::uint32_t handle ) { ++m_vo_ducks; m_audio.unduck( handle ); };
        m_vo_hooks.viewports = [ this ]( ) { return static_cast< std::int32_t >( m_race.world.viewports ); };
        m_vo_hooks.boat_ok = [ this ]( const void* boat ) { return race_session_vo_boat_ok( m_race, boat ); };
        std::vector< std::uint8_t > bytes;
        if ( !m_archive.read( "VuDBAsset/VoiceOverDB", bytes ) )
        {
            LOG_WARNING( "voice over: VuDBAsset/VoiceOverDB not in the pack - the manager stays empty (UNKNOWN)" );
            return;
        }
        m_vo_db = c_reader( bytes ).parse( );
        vo_load( m_vo, member( m_vo_db, "VuDBAsset" ), m_vo_hooks );
        LOG_INFO( "voice over: VoiceOverDB loaded (slot 5 0x4B7970) - %u lines, ducking '%s' %.3f", static_cast< unsigned >( m_vo.entries.size( ) ),
                  m_vo.duck_category.c_str( ), m_vo.duck_volume );
    }
    // VuStringDBImpl (world/strings.hxx), the HUD's m_string_db; m_string_asset the loaded document.
    string_db_t m_string_db;
    value_t m_string_asset;
    bool m_string_db_ready = false;
    logic_game_t m_logic_game;
    int m_logic_unrecreated = 0;
    // UpdateBranchProbabilities events reached without their VuParams (UNKNOWN, graph.hxx).
    int m_waypoint_params_unknown = 0;
    // Props whose pose failed (no instance / clip): UNKNOWN, reported once.
    int m_pose_unknown = 0;
    // --drive: let the AI controller steer the player boat round the gate
    // chain, so an unattended bench run exercises anything that needs the
    // player to actually move.
    bool m_drive = false;
    // Distance the player has travelled and how many graph events have fired,
    // so a run can show that a trigger fired AFTER motion rather than at t=0.
    float m_driven = 0.0f;
    int m_fired = 0;
    float m_last[ 2 ]{};
    bool m_tracked = false;
    float m_reported = 0.0f;
    int m_ticks = 0;
    std::string m_aim;
    int m_probes = 0;
    int m_draws = 0;
};

#include <workspace/core/world/graph.hxx>
#include <workspace/core/world/menu.hxx>
#include <workspace/core/world/external.hxx>
#include <workspace/core/world/dock.hxx>
#include <workspace/core/world/msgbox.hxx>
#include <workspace/core/world/saves.hxx>
#include <workspace/core/world/motion.hxx>
#include <workspace/core/world/animate.hxx>
#include <workspace/core/world/entities.hxx>
#include <workspace/core/world/huds.hxx>
#include <workspace/core/world/front.hxx>
#include <workspace/core/world/models.hxx>
#include <workspace/core/world/prewarm.hxx>
