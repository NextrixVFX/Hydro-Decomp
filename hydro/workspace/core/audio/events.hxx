#pragma once

// The FMOD Designer event runtime (fmod_eventMetro.dll 4.43) the game calls through its FMOD imports, recreated from
// the DLL's decompilation. hydro-tools/audio/SPEC.md holds the rules with the DLL address of each; the comments
// below cite them as "SPEC Qn" and by address. hydro-tools/audio/fmod/fmod_eventMetro.dll.c is the decompile.
//
// Handles: FMOD hands the game an Event* that stays the same for an instance slot, so a holder that still references
// a stolen instance controls its new owner (retail behaviour). Ours are (template << 8 | slot) + 1, equally stable.
//
// DSP envelopes (FMOD Distortion / Highpass / Lowpass / Lowpass Simple / IT Lowpass; 115 envelopes, mostly engines)
// are NOT applied yet: FMOD's DSP effects are fmodex code (SUBSTITUTION, flagged - they are skipped, not imitated).
// Reverb (no reverb definitions in the data), occlusion and doppler are likewise not applied.

#include <workspace/core/audio/bank.hxx>
#include <workspace/core/audio/dsp.hxx>
#include <workspace/core/audio/fev.hxx>
#include <workspace/core/audio/fmodex.hxx>
#include <workspace/core/audio/mixer.hxx>
#include <workspace/core/audio/reverb.hxx>
#include <workspace/utility/logger.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <memory>
#include <string>
#include <vector>

namespace audio
{
    // FMOD_EVENT_CALLBACKTYPE
    enum : int { k_cb_syncpoint = 0, k_cb_sounddef_start = 1, k_cb_sounddef_end = 2, k_cb_stolen = 3, k_cb_finished = 4,
                 k_cb_started = 9, k_cb_selectindex = 10 };

    struct event_system_t
    {
        // ---- what the platform hands in ----
        mixer_t* mixer = nullptr;
        // The CRT rand (MSVCR110's, shared with the game: fmod_event imports the same rand on the same thread).
        std::function< int( ) > rand;
        // Reads a pack asset ("VuAudioProjectAsset/X", "VuAudioBankAsset/X").
        std::function< bool( const std::string&, std::vector< std::uint8_t >& ) > read;
        // An event callback: the game's function at `callback` with (event, type, param1, param2, userdata). Answers
        // the FMOD_RESULT the game function returns.
        std::function< int( std::uint32_t callback, std::uint32_t event, int type, const char* p1, int* p2, std::uintptr_t userdata ) > call;

        // ---- FMOD::EventSystem ----

        // getEvent 0x64C348 (mode 1 = FMOD_EVENT_NONBLOCKING). Answers FMOD_RESULT: 0 ok, 74 FMOD_ERR_EVENT_NOTFOUND,
        // 83 FMOD_ERR_EVENT_FAILED (no instance free under a fail mode).
        int get_event( const char* path, std::uint32_t* out )
        {
            if ( out ) *out = 0;
            const int t = find_template( path ? path : "" );
            if ( t < 0 )
            {
                if ( m_missing.insert( path ? path : "" ).second )
                    LOG_WARNING( "audio: getEvent '%s' - no such event", path ? path : "" );
                return 74;
            }
            const int slot = pick_instance( t );
            if ( slot < 0 )
                return 83;
            if ( out ) *out = handle_of( t, slot );
            return 0;
        }

        // EventSystem::getGroup 0x64C33C (a group path, e.g. "Global/Collisions/Collisions_Player"): a handle whose
        // EventGroup::getEvent (vt+0x20) takes names inside it. FMOD_ERR_EVENT_NOTFOUND when no event lies under it.
        int get_group( const char* path, std::uint32_t* out )
        {
            if ( out ) *out = 0;
            const std::string g = path ? path : "";
            const std::size_t slash = g.find( '/' );
            if ( slash == std::string::npos ) return 74;
            project( g.substr( 0, slash ) );
            const std::string prefix = fold( g ) + "/";
            auto it = m_by_path.lower_bound( prefix );
            if ( it == m_by_path.end( ) || it->first.compare( 0, prefix.size( ), prefix ) != 0 ) return 74;
            m_groups.push_back( g );
            if ( out ) *out = static_cast< std::uint32_t >( m_groups.size( ) );
            return 0;
        }

        int group_event( std::uint32_t group, const char* name, std::uint32_t* out )
        {
            if ( out ) *out = 0;
            if ( group == 0 || group > m_groups.size( ) ) return 74;
            return get_event( ( m_groups[ group - 1 ] + "/" + ( name ? name : "" ) ).c_str( ), out );
        }

        void set_callback( std::uint32_t h, std::uint32_t callback, std::uintptr_t userdata )
        {
            if ( instance_t* e = inst( h ) ) { e->callback = callback; e->userdata = userdata; }
        }

        void start( std::uint32_t h )
        {
            if ( instance_t* e = inst( h ) )
                event_start( *e );
        }

        void stop( std::uint32_t h, bool immediate )
        {
            if ( instance_t* e = inst( h ) )
                event_stop( *e, immediate, true );
        }

        // set3DAttributes 0x64C358: null position / velocity = not given (kept).
        void attributes( std::uint32_t h, const float* position, const float* velocity )
        {
            instance_t* e = inst( h );
            if ( !e ) return;
            if ( position ) { e->pos[ 0 ] = position[ 0 ]; e->pos[ 1 ] = position[ 1 ]; e->pos[ 2 ] = position[ 2 ]; }
            if ( velocity ) { e->vel[ 0 ] = velocity[ 0 ]; e->vel[ 1 ] = velocity[ 1 ]; e->vel[ 2 ] = velocity[ 2 ]; }
            e->moved = true;
        }

        // getParameter 0x64C350 (by name). Answers FMOD_RESULT; *out = a parameter handle.
        int get_parameter( std::uint32_t h, const char* name, std::uint32_t* out )
        {
            if ( out ) *out = 0;
            instance_t* e = inst( h );
            if ( !e || !name ) return 1;
            const fev_event_t& ev = *e->tpl->ev;
            // sub_1001E5F0: the instance's parameters by name through sub_10004950, FMOD's own case-insensitive
            // compare (A-Z folded to a-z) - the game asks "intensity" of events whose parameter is "Intensity".
            const auto same = []( const std::string& a, const char* b ) {
                std::size_t i = 0;
                for ( ;; ++i )
                {
                    char x = i < a.size( ) ? a[ i ] : '\0', y = b[ i ];
                    if ( static_cast< unsigned char >( x - 'A' ) <= 25u ) x = static_cast< char >( x + 32 );
                    if ( static_cast< unsigned char >( y - 'A' ) <= 25u ) y = static_cast< char >( y + 32 );
                    if ( x != y ) return false;
                    if ( !x ) return true;
                }
            };
            for ( std::size_t i = 0; i < ev.params.size( ); ++i )
                if ( same( ev.params[ i ].name, name ) )
                {
                    if ( out ) *out = ( h << 8 ) | static_cast< std::uint32_t >( i + 1 );
                    return 0;
                }
            return 75;   // FMOD_ERR_EVENT_PARAMETER_NOTFOUND (the game only tests != 0)
        }

        // EventParameter::setValue 0x64C34C (SPEC Q8): stores clamp((x - min) / (max - min), 0, 1); while playing with a
        // seek speed it becomes the seek target instead.
        void set_value( std::uint32_t ph, float x )
        {
            instance_t* e = inst( ph >> 8 );
            const std::uint32_t i = ( ph & 0xFF ) - 1;
            if ( !e || i >= e->params.size( ) ) return;
            const fev_param_t& d = e->tpl->ev->params[ i ];
            if ( automatic( d ) != 0 ) return;   // automatic ((distance) / angles)
            float v = d.max != d.min ? ( x - d.min ) / ( d.max - d.min ) : 0.0f;
            v = std::fmin( std::fmax( v, 0.0f ), 1.0f );
            param_t& p = e->params[ i ];
            p.user_set = true;
            if ( e->playing && d.seek_speed != 0.0f )
                p.target = v, p.seeking = true;
            else
                p.value = v;
        }

        // EventCategory::setVolume (vtable +32; 100101D0) / setPaused (+48; sub_100104B0), by the name getCategory used.
        void category_volume( const char* name, float v )
        {
            if ( category_t* c = category( name ) ) c->user_volume = std::fmin( std::fmax( v, 0.0f ), 1.0f );
        }
        void category_paused( const char* name, bool paused )
        {
            if ( category_t* c = category( name ) ) c->paused = paused;
        }
        bool has_category( const char* name ) { return category( name ) != nullptr; }
        float category_gain( const char* name )
        {
            category_t* c = category( name );
            return c ? chain_volume( c ) : 1.0f;
        }
        bool category_paused_chain( const char* name )
        {
            category_t* c = category( name );
            return c && chain_paused( c );
        }

        // EventSystem::set3DListenerAttributes 0x64C310 (listener 0).
        void listener( const float* position, const float* velocity, const float* forward, const float* up )
        {
            for ( int k = 0; k < 3; ++k )
            {
                if ( position ) m_listener.pos[ k ] = position[ k ];
                if ( velocity ) m_listener.vel[ k ] = velocity[ k ];
                if ( forward ) m_listener.forward[ k ] = forward[ k ];
                if ( up ) m_listener.up[ k ] = up[ k ];
            }
            m_listener_moved = true;
        }
        const fmodex_listener_t& listener( ) const { return m_listener; }

        // What the race's destructors do through FMOD before their images go: every event registered with `callback`
        // (0x50FBB0, its userdata a holder inside a boat / entity image) gets setCallback( e, 0, 0 ) and an immediate
        // stop (VuAudioEmitterEntity 0x5F3A60, the boat slots' release). Answers how many were released.
        int release_callbacks( std::uint32_t callback )
        {
            int n = 0;
            for ( auto& t : m_templates )
                for ( auto& e : t.instances )
                    if ( e.callback == callback )
                    {
                        e.callback = 0;
                        e.userdata = 0;
                        event_stop( e, true, false );
                        ++n;
                    }
            return n;
        }

        // ---- reverb (SPEC-reverb.md) ----
        // The presets: every loaded project's reverb definitions by name (a later one of the same name replaces it).
        bool reverb_preset( const char* name, reverb_props_t& out )
        {
            if ( !name ) return false;
            if ( m_master.name.empty( ) ) project( "Global" );
            const auto it = m_presets.find( name );
            if ( it == m_presets.end( ) ) return false;
            out = it->second;
            return true;
        }
        // EventSystem::createReverb (System::createReverb sub_100CE150: active, 3D, no DSP of its own; marks 3D in use).
        std::uint32_t reverb_create( )
        {
            m_reverbs.push_back( { } );
            m_reverb_in_use = true;
            return static_cast< std::uint32_t >( m_reverbs.size( ) );
        }
        void reverb_attributes( std::uint32_t id, const float* pos, float mn, float mx )   // Reverb::set3DAttributes 0x10081200
        {
            if ( id == 0 || id > m_reverbs.size( ) ) return;
            zone_t& z = m_reverbs[ id - 1 ];
            if ( pos ) { z.pos[ 0 ] = pos[ 0 ]; z.pos[ 1 ] = pos[ 1 ]; z.pos[ 2 ] = pos[ 2 ]; }
            z.mn = mn > mx ? mx : mn;
            z.mx = mx;
        }
        void reverb_properties( std::uint32_t id, const reverb_props_t& p )
        {
            if ( id && id <= m_reverbs.size( ) ) m_reverbs[ id - 1 ].props = reverb_clamp( p );
        }
        void reverb_active( std::uint32_t id, bool on )
        {
            if ( id && id <= m_reverbs.size( ) ) m_reverbs[ id - 1 ].active = on;
        }
        void reverb_release( std::uint32_t id )
        {
            if ( id && id <= m_reverbs.size( ) ) { m_reverbs[ id - 1 ].used = false; m_reverbs[ id - 1 ].active = false; }
        }
        void reverb_release_all( )
        {
            for ( zone_t& z : m_reverbs ) { z.used = false; z.active = false; }
        }
        // EventSystem::setReverbAmbientProperties (System::setReverbAmbientProperties: sys+0x64E4).
        void reverb_ambient( const reverb_props_t& p )
        {
            m_ambient = p;
            bool zones = false;
            for ( const zone_t& z : m_reverbs ) zones = zones || z.used;
            m_reverb_in_use = zones || p.environment != -1;   // sys+0x64E0: 0 only for OFF with no 3D reverbs
        }

        // EventSystem::update 0x64C304, once per game frame, `dt_ms` the frame's time.
        void update( float dt_ms )
        {
            // System::update's first step: the 3D reverb morph (sub_100CFB90) into the SFX reverb DSP.
            if ( mixer && m_reverb_in_use )
            {
                reverb_morph_t mo;
                for ( const zone_t& z : m_reverbs )
                {
                    if ( !z.used || !z.active ) continue;
                    const float w = reverb_weight( m_listener.pos, z.pos, z.mn, z.mx );
                    if ( w >= 0.001f ) { mo.accumulate( z.props, w ); mo.total += w; }
                }
                if ( mo.total < 1.0f )
                {
                    if ( m_ambient.environment == -1 ) mo.a[ 1 ] += std::exp( -20.000001f ) * ( 1.0f - mo.total );
                    else mo.accumulate( m_ambient, 1.0f - mo.total );
                    mo.total = 1.0f;
                }
                const reverb_props_t out = reverb_clamp( mo.average( 1.0f / mo.total ) );
                if ( std::memcmp( &out, &m_reverb_last, sizeof( out ) ) != 0 )
                {
                    int zones = 0;
                    for ( const zone_t& z : m_reverbs ) zones += z.used && z.active ? 1 : 0;
                    LOG_VERBOSE( "audio: reverb now Room %d RoomHF %d Decay %.2f Refl %d Reverb %d (%d zones active, zone weight %.2f)",
                                 out.room, out.room_hf, out.decay_time, out.reflections, out.reverb, zones, mo.total );
                    m_reverb_last = out;
                    mixer->set_reverb( out );
                }
            }
            for ( auto& t : m_templates )
                for ( auto& e : t.instances )
                    if ( e.playing )
                        event_update( e, dt_ms );
            m_listener_moved = false;
        }

        // Ours (--verbose): the `n` loudest playing channels as "gain path" lines.
        std::string loudest( int n ) const
        {
            std::vector< std::pair< float, std::string > > all;
            for ( const auto& t : m_templates )
                for ( const auto& e : t.instances )
                    if ( e.playing )
                        for ( const auto& layer : e.es )
                            for ( const auto& x : layer )
                                for ( const auto& c : x.children )
                                    all.push_back( { c.last_gain, t.ev->path } );
            std::sort( all.begin( ), all.end( ), []( const auto& a, const auto& b ) { return a.first > b.first; } );
            std::string out;
            char line[ 160 ];
            for ( int k = 0; k < n && k < static_cast< int >( all.size( ) ); ++k )
            {
                std::snprintf( line, sizeof( line ), "\n    %.3f %s", all[ k ].first, all[ k ].second.c_str( ) );
                out += line;
            }
            return out;
        }

        int playing_count( ) const
        {
            int n = 0;
            for ( const auto& t : m_templates )
                for ( const auto& e : t.instances )
                    n += e.playing ? 1 : 0;
            return n;
        }

    private:
        struct project_t
        {
            fev_project_t fev;
            std::vector< std::shared_ptr< bank_t > > banks;
            struct sd_state_t { int last = -1, seq = -1, pos = -1; std::vector< int > table; };
            std::vector< sd_state_t > sd;     // per sound def (the sound def's own state: sd+0x18 .. +0x24)
        };

        struct child_t
        {
            std::uint32_t voice = 0;
            float sd_vol = 1.0f, sd_pitch = 1.0f;
            float offset[ 3 ] = { };          // random 3D position offset (SPEC Q5)
            float delay = 0.0f;               // trigger delay left (ms); the voice is paused until it runs out
            bool delay_fresh = false;         // flag 0x800: the first frame is not counted
            int entry = 0;
            int channels = 1;
            float last_gain = 0.0f;           // ours: the louder side of its last levels (--verbose report)
        };

        struct es_t                            // EventSound (SPEC Q2)
        {
            bool oneshot = false, play_to_end = false;
            bool done = false;                 // ES 0x100
            bool played = false;               // ES 0x80
            bool reroll = true;                // ES 0x400
            bool in_region = false;
            float timer = 0.0f;
            int total = 0;
            int prev = -1;                     // sequential position (es+0x40)
            int pos = -1;                      // shuffle position (es+0x48)
            std::vector< int > table;          // shuffle table (es+0x44)
            float shared_vol = 1.0f, shared_pitch = 1.0f;   // pitch / volume rolled once when recalc mode != 0
            std::vector< child_t > children;   // one-shot children; a loop uses children[0] as its own channel
        };

        struct param_t
        {
            float value = 0.0f, prev = 0.0f, target = 0.0f;
            bool seeking = false, user_set = false;
        };

        struct template_t;
        struct instance_t
        {
            template_t* tpl = nullptr;
            int slot = 0;
            bool playing = false;
            std::uint64_t started = 0;         // start clock (stealing order)
            std::uint32_t callback = 0;
            std::uintptr_t userdata = 0;
            float pos[ 3 ] = { }, vel[ 3 ] = { };
            bool moved = true;
            float user_volume = 1.0f;
            float pitch_offset = 0.0f;         // ev+0x3C
            float vol_rand = 1.0f;             // the rolled randomisation factor (dropped once a fade-in ends)
            bool vol_rand_live = true;
            float spawn_intensity = 1.0f;      // ev+0xB0
            int fade = 0;                      // 0 none, 1 fading in, 2 fading out
            float fade_left = 0.0f;            // ms
            bool auto_stop = false;            // ev flag 0x80000
            std::vector< param_t > params;
            std::vector< std::vector< es_t > > es;   // [layer][sound]
        };

        struct template_t
        {
            project_t* project = nullptr;
            const fev_event_t* ev = nullptr;
            int index = 0;
            int last_slot = -1;
            std::vector< instance_t > instances;
            std::vector< std::string > category_path;
        };

        struct category_t
        {
            std::string name;
            float volume = 1.0f, user_volume = 1.0f;
            bool paused = false;
            category_t* parent = nullptr;
            std::vector< std::unique_ptr< category_t > > children;
        };

        // ---- loading ----
        project_t* project( const std::string& name )
        {
            auto it = m_projects.find( name );
            if ( it != m_projects.end( ) )
                return it->second.get( );
            auto p = std::make_unique< project_t >( );
            std::vector< std::uint8_t > bytes;
            if ( !read || !read( "VuAudioProjectAsset/" + name, bytes ) || !fev_parse( bytes, name, p->fev ) )
            {
                LOG_WARNING( "audio: project '%s' did not load", name.c_str( ) );
                m_projects[ name ] = nullptr;
                return nullptr;
            }
            for ( const std::string& b : p->fev.banks )
            {
                auto bank = std::make_shared< bank_t >( );
                std::vector< std::uint8_t > data;
                if ( read( "VuAudioBankAsset/" + b, data ) && bank->load( b, data ) )
                    p->banks.push_back( bank );
                else
                {
                    LOG_WARNING( "audio: bank '%s' of project '%s' did not load", b.c_str( ), name.c_str( ) );
                    p->banks.push_back( nullptr );
                }
            }
            p->sd.resize( p->fev.defs.size( ) );
            for ( const auto& d : p->fev.reverbs ) m_presets[ d.first ] = d.second;
            merge_category( m_master, p->fev.category );
            project_t* raw = p.get( );
            for ( const fev_event_t& ev : raw->fev.events )
            {
                template_t t;
                t.project = raw;
                t.ev = &ev;
                t.index = static_cast< int >( m_templates.size( ) );
                // max playbacks: clamped 1..127 (sub_10019580)
                const int n = static_cast< int >( std::fmin( std::fmax( static_cast< float >( ev.max_playbacks ), 1.0f ), 127.0f ) );
                t.instances.resize( static_cast< std::size_t >( n ) );
                for ( int s = 0; s < n; ++s ) { t.instances[ s ].tpl = nullptr; t.instances[ s ].slot = s; }
                if ( !ev.categories.empty( ) )
                {
                    std::string c = ev.categories[ 0 ];
                    std::size_t a = 0;
                    while ( a <= c.size( ) )
                    {
                        const std::size_t b = c.find( '/', a );
                        t.category_path.push_back( c.substr( a, b == std::string::npos ? std::string::npos : b - a ) );
                        if ( b == std::string::npos ) break;
                        a = b + 1;
                    }
                }
                m_by_path[ fold( ev.path ) ] = t.index;
                m_templates.push_back( std::move( t ) );
            }
            for ( auto& t : m_templates )
                for ( auto& e : t.instances )
                    e.tpl = &t;
            LOG_INFO( "audio: project '%s' - %u events, %u sound defs", name.c_str( ), unsigned( raw->fev.events.size( ) ), unsigned( raw->fev.defs.size( ) ) );
            m_projects[ name ] = std::move( p );
            return raw;
        }

        static void merge_category( category_t& into, const fev_category_t& from )
        {
            if ( into.name.empty( ) ) { into.name = from.name; into.volume = from.volume; }
            for ( const fev_category_t& k : from.children )
            {
                category_t* found = nullptr;
                for ( auto& c : into.children )
                    if ( c->name == k.name ) found = c.get( );
                if ( !found )
                {
                    into.children.push_back( std::make_unique< category_t >( ) );
                    found = into.children.back( ).get( );
                    found->parent = &into;
                    found->name = k.name;
                    found->volume = k.volume;
                }
                merge_category( *found, k );
            }
        }

        // getCategory (0x64C338): a path from the master category ("game/sfx"), or a single name ("game", "ui",
        // "music", "master"). "master" is the root itself.
        category_t* category( const char* name )
        {
            if ( !name ) return nullptr;
            if ( m_master.name.empty( ) ) project( "Global" );
            const std::string path = name;
            if ( path == m_master.name ) return &m_master;
            category_t* c = &m_master;
            std::size_t a = 0;
            while ( c && a <= path.size( ) )
            {
                const std::size_t b = path.find( '/', a );
                const std::string part = path.substr( a, b == std::string::npos ? std::string::npos : b - a );
                category_t* next = nullptr;
                for ( auto& k : c->children ) if ( k->name == part ) next = k.get( );
                c = next;
                if ( b == std::string::npos ) break;
                a = b + 1;
            }
            return c;
        }

        category_t* category_of( const template_t& t )
        {
            category_t* c = &m_master;
            for ( std::size_t i = 0; i < t.category_path.size( ); ++i )
            {
                if ( i == 0 && t.category_path[ 0 ] == "master" ) continue;
                category_t* next = nullptr;
                for ( auto& k : c->children ) if ( k->name == t.category_path[ i ] ) next = k.get( );
                if ( !next ) break;
                c = next;
            }
            return c;
        }

        // Volumes multiply down the tree (each category a ChannelGroup under its parent's; SPEC Q7).
        static float chain_volume( const category_t* c )
        {
            float v = 1.0f;
            for ( ; c; c = c->parent ) v *= c->volume * c->user_volume;
            return v;
        }
        static bool chain_paused( const category_t* c )
        {
            for ( ; c; c = c->parent ) if ( c->paused ) return true;
            return false;
        }

        int find_template( const std::string& path )
        {
            const std::size_t slash = path.find( '/' );
            if ( slash == std::string::npos ) return -1;
            project( path.substr( 0, slash ) );
            auto it = m_by_path.find( fold( path ) );
            return it == m_by_path.end( ) ? -1 : it->second;
        }

        std::uint32_t handle_of( int t, int slot ) const { return ( static_cast< std::uint32_t >( t ) << 8 | static_cast< std::uint32_t >( slot ) ) + 1; }

        instance_t* inst( std::uint32_t h )
        {
            if ( h == 0 ) return nullptr;
            const std::uint32_t v = h - 1, t = v >> 8, s = v & 0xFF;
            if ( t >= m_templates.size( ) || s >= m_templates[ t ].instances.size( ) ) return nullptr;
            return &m_templates[ t ].instances[ s ];
        }

        // FMOD resolves group and event names with its case-insensitive compare (sub_10004950: A-Z folded) - the game
        // asks for "Global/UI_and_menu/low_boost_beep" of an event authored "UI_and_Menu".
        static std::string fold( std::string t )
        {
            for ( char& c : t )
                if ( static_cast< unsigned char >( c - 'A' ) <= 25u ) c = static_cast< char >( c + 32 );
            return t;
        }

        int R( ) { return rand ? rand( ) : 0; }
        float R01( ) { return static_cast< float >( R( ) ) * 3.0518509e-05f; }

        // getEvent's instance choice (sub_10011950, SPEC Q6): round-robin from the last index, the first not playing;
        // else by the max-playbacks behaviour.
        int pick_instance( int ti )
        {
            template_t& t = m_templates[ static_cast< std::size_t >( ti ) ];
            const int n = static_cast< int >( t.instances.size( ) );
            for ( int k = 1; k <= n; ++k )
            {
                const int s = ( t.last_slot + k ) % n;
                if ( !t.instances[ s ].playing ) { t.last_slot = s; return s; }
            }
            const std::uint32_t f = t.ev->max_playbacks_flags;
            const int behaviour = f == 2 ? 0x200 : f == 3 ? 0x400 : f == 4 ? 0x800 : f == 5 ? 0x800000 : 0x100;
            int victim = -1;
            if ( n == 1 && behaviour != 0x800 ) victim = 0;
            else if ( behaviour == 0x800 ) return -1;
            else if ( behaviour == 0x200 )
            {
                for ( int s = 0; s < n; ++s ) if ( victim < 0 || t.instances[ s ].started > t.instances[ victim ].started ) victim = s;
            }
            else if ( behaviour == 0x400 || behaviour == 0x800000 )
            {
                // quietest: this runtime has no per-instance audibility yet - oldest stands in (SUBSTITUTION, flagged)
                for ( int s = 0; s < n; ++s ) if ( victim < 0 || t.instances[ s ].started < t.instances[ victim ].started ) victim = s;
            }
            else
            {
                for ( int s = 0; s < n; ++s ) if ( victim < 0 || t.instances[ s ].started < t.instances[ victim ].started ) victim = s;
            }
            instance_t& e = t.instances[ victim ];
            if ( fire( e, k_cb_stolen, nullptr, nullptr ) != 0 ) return -1;
            event_stop( e, true, true );
            t.last_slot = victim;
            return victim;
        }

        int fire( instance_t& e, int type, const char* p1, int* p2 )
        {
            if ( !e.callback || !call ) return 0;
            return call( e.callback, handle_of( e.tpl->index, e.slot ), type, p1, p2, e.userdata );
        }

        const std::uint8_t* defdef( const project_t& p, std::uint32_t i ) const
        {
            return i < p.fev.defdefs.size( ) ? p.fev.defdefs[ i ].data( ) : nullptr;
        }
        static std::uint32_t dd_u32( const std::uint8_t* d, int at ) { std::uint32_t v; std::memcpy( &v, d + at, 4 ); return v; }
        static float dd_f32( const std::uint8_t* d, int at ) { float v; std::memcpy( &v, d + at, 4 ); return v; }
        static std::uint16_t dd_u16( const std::uint8_t* d, int at ) { std::uint16_t v; std::memcpy( &v, d + at, 2 ); return v; }
        // The 74-byte defdef on disk (SPEC Q0, sub_10035580): playmode, spawn min, spawn max, max spawned, volume,
        // vol method, vol rand min, max, randomisation, pitch, pitch method, pitch rand min, max, randomisation,
        // pitch recalc, pos rand min, max, trigger delay min u16, max u16, spawn count u16.
        enum { dd_play = 0, dd_tmin = 4, dd_tmax = 8, dd_maxspawn = 12, dd_vol = 16, dd_volm = 20, dd_vlo = 24, dd_vhi = 28,
               dd_vr = 32, dd_pitch = 36, dd_pitchm = 40, dd_plo = 44, dd_phi = 48, dd_pr = 52, dd_recalc = 56, dd_rmin = 60,
               dd_rmax = 64, dd_tdmin = 68, dd_tdmax = 70, dd_count = 72 };

        // ---- start / stop ----
        void event_start( instance_t& e )
        {
            const fev_event_t& ev = *e.tpl->ev;
            if ( e.playing ) event_stop( e, true, false );   // a restart: fire = 0 (SPEC Q6)
            e.started = ++m_clock;
            e.params.assign( ev.params.size( ), param_t{ } );
            e.es.assign( ev.layers.size( ), { } );
            for ( std::size_t l = 0; l < ev.layers.size( ); ++l )
            {
                e.es[ l ].resize( ev.layers[ l ].sounds.size( ) );
                for ( std::size_t s = 0; s < ev.layers[ l ].sounds.size( ); ++s )
                {
                    es_t& x = e.es[ l ][ s ];
                    const std::uint32_t f = ev.layers[ l ].sounds[ s ].flags;
                    x.play_to_end = ( f & 2 ) != 0;
                    x.oneshot = !x.play_to_end && ( f & 1 ) != 0;
                    // sequential file value 8 restarts at entry 0 every start (sub_10024D40 / sub_10020A00)
                    const std::uint8_t* dd = def_dd( e, ev.layers[ l ].sounds[ s ].def );
                    if ( dd && ( ( dd_u32( dd, dd_play ) >> 2 ) & 3 ) == 2 && !( dd_u32( dd, dd_play ) & 1 ) ) x.prev = -1;
                }
            }
            // rolled at start: the pitch-random offset (sub_10016280), the volume randomisation (sub_100148D0) and the
            // spawn intensity (sub_10016B00)
            float v = ( R( ) * 2.0f / 32767.0f ) * ev.pitch_rand;
            if ( ( ev.flags & 0xC0000000u ) == 0x40000000u ) v = static_cast< int >( v * 48.0f + 0.5f ) / 48.0f;
            else if ( ( ev.flags & 0xC0000000u ) == 0x80000000u ) v = static_cast< int >( v * 24.0f + 0.5f ) / 24.0f;
            e.pitch_offset = v - ev.pitch_rand;
            e.vol_rand = ev.volume_rand != 0.0f ? R01( ) * ev.volume_rand + ( 1.0f - ev.volume_rand ) : 1.0f;
            e.vol_rand_live = true;
            e.spawn_intensity = ev.spawn_intensity;
            if ( ev.spawn_intensity_rand != 0.0f )
                e.spawn_intensity = ev.spawn_intensity * std::pow( 1.0f + ev.spawn_intensity_rand, R( ) * 2.0f / 32767.0f - 1.0f );
            e.spawn_intensity = std::fmax( e.spawn_intensity, 0.0f );
            // simple events get 0x80000 when the sound is a one-shot with no spawn time (sub_10024010 / sub_1002E8A0)
            e.auto_stop = ( ev.flags & 0x80000u ) != 0;
            if ( ( ev.type & 0x18 ) == 0x10 && !ev.layers.empty( ) && !ev.layers[ 0 ].sounds.empty( ) )
            {
                const fev_sound_t& s = ev.layers[ 0 ].sounds[ 0 ];
                const std::uint8_t* dd = def_dd( e, s.def );
                if ( ( s.flags & 1 ) && !( s.flags & 2 ) && dd && dd_u32( dd, dd_tmin ) == 0 && dd_u32( dd, dd_tmax ) == 0 ) e.auto_stop = true;
            }
            e.fade = ev.fade_in ? 1 : 0;
            e.fade_left = static_cast< float >( ev.fade_in );
            e.moved = true;
            e.playing = true;
            fire( e, k_cb_started, nullptr, nullptr );
        }

        // Event::stop (sub_1001C420): non-immediate with a fade-out fades first; immediate stops every channel. A
        // looping sound fires SOUNDDEF_END as it stops; children stop silently. EVENTFINISHED when `notify`.
        void event_stop( instance_t& e, bool immediate, bool notify )
        {
            if ( !e.playing ) return;
            const fev_event_t& ev = *e.tpl->ev;
            if ( !immediate && ev.fade_out )
            {
                if ( e.fade == 2 ) return;
                e.fade_left = e.fade == 1 && ev.fade_in
                    ? static_cast< float >( ev.fade_out ) - static_cast< int >( ( e.fade_left / ev.fade_in ) * ev.fade_out )
                    : static_cast< float >( ev.fade_out );
                e.fade = 2;
                return;
            }
            for ( std::size_t l = 0; l < e.es.size( ); ++l )
                for ( std::size_t s = 0; s < e.es[ l ].size( ); ++s )
                {
                    es_t& x = e.es[ l ][ s ];
                    if ( !x.oneshot && !x.children.empty( ) )
                        fire( e, k_cb_sounddef_end, def_name( e, ev.layers[ l ].sounds[ s ].def ), nullptr );
                    for ( child_t& c : x.children )
                        if ( mixer ) mixer->stop( c.voice );
                    x.children.clear( );
                }
            e.playing = false;
            e.fade = 0;
            if ( notify )
                fire( e, k_cb_finished, nullptr, nullptr );
        }

        const std::uint8_t* def_dd( const instance_t& e, std::uint16_t def ) const
        {
            const project_t& p = *e.tpl->project;
            return def < p.fev.defs.size( ) ? defdef( p, p.fev.defs[ def ].defdef ) : nullptr;
        }
        const char* def_name( const instance_t& e, std::uint16_t def ) const
        {
            const project_t& p = *e.tpl->project;
            return def < p.fev.defs.size( ) ? p.fev.defs[ def ].name.c_str( ) : "";
        }

        // ---- entry selection (sub_1003EFD0 / sub_1002D260, SPEC Q1) ----
        void shuffle( std::vector< int >& t )
        {
            const int n = static_cast< int >( t.size( ) );
            if ( n < 2 ) return;
            const int last = t[ n - 1 ];
            for ( int i = 0; i < n; ++i ) { const int j = i + R( ) % ( n - i ); std::swap( t[ i ], t[ j ] ); }
            if ( t[ 0 ] == last ) { const int j = R( ) % ( n - 1 ); std::swap( t[ 0 ], t[ j + 1 ] ); }
        }

        int select( instance_t& e, es_t& x, std::uint16_t def_index )
        {
            project_t& p = *e.tpl->project;
            if ( def_index >= p.fev.defs.size( ) ) return -1;
            const fev_def_t& d = p.fev.defs[ def_index ];
            project_t::sd_state_t& sd = p.sd[ def_index ];
            const std::uint8_t* dd = defdef( p, d.defdef );
            const std::uint32_t file = dd ? dd_u32( dd, dd_play ) : 0;
            const int n = static_cast< int >( d.entries.size( ) );
            const int kind = ( file >> 2 ) & 3, A = file & 1, B = ( file >> 1 ) & 1;
            if ( kind == 3 )   // programmer selected (sub_1002D260)
            {
                int idx = 0;
                if ( e.callback )
                {
                    int v = n;
                    const int res = fire( e, k_cb_selectindex, d.name.c_str( ), &v );
                    if ( res != 0 ) idx = -1;
                    else if ( v >= 0 && v < n ) idx = v;
                }
                return idx;
            }
            if ( n <= 1 ) return 0;
            int idx = 0;
            switch ( kind )
            {
            case 0:
            {
                std::uint32_t sum = 0;
                for ( const auto& en : d.entries ) sum += en.weight;
                if ( sum == 0 ) { idx = 0; break; }
                const std::uint32_t r = static_cast< std::uint32_t >( R( ) ) % sum;
                std::uint32_t acc = 0;
                for ( int i = 0; i < n; ++i ) { acc += d.entries[ i ].weight; if ( acc > r ) { idx = i; break; } }
                if ( !A && idx == sd.last && d.entries[ idx ].type != 2 ) idx = ( idx + 1 ) % n;
                else if ( !B && d.entries[ idx ].type == 2 && sd.last >= 0 && d.entries[ sd.last ].type == 2 )
                {
                    for ( int j = 1; j < n; ++j ) if ( d.entries[ ( idx + j ) % n ].type != 2 ) { idx = ( idx + j ) % n; break; }
                }
                break;
            }
            case 1:
                if ( A )
                {
                    if ( static_cast< int >( sd.table.size( ) ) != n ) { sd.table.resize( n ); for ( int i = 0; i < n; ++i ) sd.table[ i ] = i; shuffle( sd.table ); sd.pos = -1; }
                    if ( ++sd.pos >= n ) { sd.pos = 0; shuffle( sd.table ); }
                    idx = sd.table[ sd.pos ];
                }
                else
                {
                    if ( static_cast< int >( x.table.size( ) ) != n ) { x.table.resize( n ); for ( int i = 0; i < n; ++i ) x.table[ i ] = i; shuffle( x.table ); x.pos = -1; }
                    if ( ++x.pos >= n ) { x.pos = 0; shuffle( x.table ); }
                    idx = x.table[ x.pos ];
                }
                break;
            case 2:
                if ( A && B ) { idx = ++sd.seq; if ( idx >= n ) idx = 0; sd.seq = idx; x.prev = idx; }
                else { idx = x.prev + 1; if ( idx >= n ) idx = 0; x.prev = idx; }
                break;
            }
            sd.last = idx;
            return idx;
        }

        // Sound-def volume factor (sub_1003F4C0) and pitch ratio (sub_1003F320), SPEC Q4.
        float roll_volume( const std::uint8_t* dd )
        {
            if ( !dd ) return 1.0f;
            const float base = dd_f32( dd, dd_vol );
            float f = 1.0f;
            if ( dd_u32( dd, dd_volm ) )
            {
                const float r = dd_f32( dd, dd_vr );
                f = r == 1.0f ? 1.0f : R01( ) * ( 1.0f - r ) + r;
            }
            else
            {
                const float lo = dd_f32( dd, dd_vlo ), hi = dd_f32( dd, dd_vhi );
                if ( lo == 1.0f && hi == 1.0f ) f = 1.0f;
                else if ( hi - lo == 0.0f ) f = hi;
                else { const int k = static_cast< int >( ( hi - lo ) * 10000.0f ); f = k ? ( R( ) % k + 1 ) * 0.0001f + lo : hi; }
            }
            return std::fmin( std::fmax( base * f, 0.0f ), 1.0f );
        }

        float roll_pitch( const std::uint8_t* dd )
        {
            if ( !dd ) return 1.0f;
            const float pitch = dd_f32( dd, dd_pitch );
            if ( dd_u32( dd, dd_pitchm ) )
            {
                float p = pitch * 4.0f;
                const float pr = dd_f32( dd, dd_pr );
                if ( pr != 0.0f ) p += ( R( ) * 2.0f / 32767.0f - 1.0f ) * pr * 4.0f;
                return std::exp2( p );
            }
            const float base = std::exp2( 4.0f * pitch ), lo = std::exp2( 4.0f * dd_f32( dd, dd_plo ) ), hi = std::exp2( 4.0f * dd_f32( dd, dd_phi ) );
            const int k = static_cast< int >( ( hi - lo ) * 10000.0f );
            const float f = ( hi - lo != 0.0f && k ) ? ( R( ) % k + 1 ) * 0.0001f + lo : hi;
            return std::fmin( std::fmax( f * base, -16.0f ), 16.0f );
        }

        // Starts one channel for a sound (sub_10017430): picks the entry, rolls volume / pitch / offset / delay, makes
        // the voice paused, SOUNDDEF_START. Answers false when nothing could play.
        bool play_channel( instance_t& e, int l, int s, child_t& c, bool loop )
        {
            const fev_event_t& ev = *e.tpl->ev;
            const fev_sound_t& rec = ev.layers[ l ].sounds[ s ];
            es_t& x = e.es[ l ][ s ];
            project_t& p = *e.tpl->project;
            if ( rec.def >= p.fev.defs.size( ) ) return false;
            const fev_def_t& d = p.fev.defs[ rec.def ];
            const std::uint8_t* dd = defdef( p, d.defdef );
            const int idx = select( e, x, rec.def );
            if ( idx < 0 || idx >= static_cast< int >( d.entries.size( ) ) ) return false;
            const fev_entry_t& en = d.entries[ idx ];
            if ( en.type != 0 ) return false;    // null / oscillator / programmer entries: nothing in the data plays
            if ( en.bank >= p.banks.size( ) || !p.banks[ en.bank ] || en.index >= p.banks[ en.bank ]->waves.size( ) ) return false;
            const std::uint32_t recalc = dd ? dd_u32( dd, dd_recalc ) & 3 : 0;
            if ( recalc == 0 || x.reroll )
            {
                x.shared_vol = roll_volume( dd );
                x.shared_pitch = roll_pitch( dd );
                x.reroll = false;
            }
            c.sd_vol = x.shared_vol;
            c.sd_pitch = x.shared_pitch;
            c.entry = idx;
            c.offset[ 0 ] = c.offset[ 1 ] = c.offset[ 2 ] = 0.0f;
            if ( dd && dd_f32( dd, dd_rmax ) > 0.0f )   // sub_1003F1E0
            {
                const float u = R01( ), r = ( 1.0f - u ) * dd_f32( dd, dd_rmin ) + u * dd_f32( dd, dd_rmax );
                const float phi = R01( ) * 6.2831855f, th = std::acos( R01( ) * 2.0f - 1.0f );
                c.offset[ 0 ] = std::cos( phi ) * r * std::sin( th );
                c.offset[ 1 ] = std::sin( phi ) * r * std::sin( th );
                c.offset[ 2 ] = std::cos( th ) * r;
            }
            const int tdmin = dd ? dd_u16( dd, dd_tdmin ) : 0, tdmax = dd ? dd_u16( dd, dd_tdmax ) : 0;
            c.delay = static_cast< float >( tdmin == tdmax ? tdmin : tdmin + ( tdmax > tdmin ? R( ) % ( tdmax - tdmin ) : 0 ) );
            c.delay_fresh = true;
            c.channels = p.banks[ en.bank ]->waves[ en.index ]->channels;
            c.voice = mixer ? mixer->play( p.banks[ en.bank ]->waves[ en.index ], loop, true ) : 0;
            int entry = idx;
            fire( e, k_cb_sounddef_start, d.name.c_str( ), &entry );
            return c.voice != 0;
        }

        // ---- per frame ----
        float envelope_y( const fev_envelope_t& env, float x ) const   // sub_100108D0
        {
            const auto& P = env.points;
            const int n = static_cast< int >( P.size( ) );
            if ( n == 1 ) return P[ 0 ].y;
            if ( n <= 0 ) return 0.0f;
            int i = 1;
            while ( i < n && !( P[ i ].x > x ) ) ++i;
            if ( i >= n ) return P[ n - 1 ].y;
            const fev_point_t& a = P[ i - 1 ];
            const fev_point_t& b = P[ i ];
            const float t = ( x - a.x ) / ( b.x - a.x );
            if ( b.flags & 1 ) return a.y + ( b.y - a.y ) * ( 3.0f * t * t - 2.0f * t * t * t );
            if ( b.flags & 2 ) return a.y + ( b.y - a.y ) * t;
            if ( b.flags & 8 )
            {
                const float lo = std::fmin( a.y, b.y ), dy = std::fabs( b.y - a.y ), u = b.y > a.y ? t : 1.0f - t;
                return lo + dy * ( 0.5f - 4.0f * ( u - 0.5f ) * ( u - 0.5f ) * ( u - 0.5f ) );
            }
            return 0.0f;   // flag 4 (log) is not used by the data
        }

        void update_params( instance_t& e, float dt )   // sub_10028880
        {
            const fev_event_t& ev = *e.tpl->ev;
            for ( std::size_t i = 0; i < ev.params.size( ); ++i )
            {
                const fev_param_t& d = ev.params[ i ];
                param_t& p = e.params[ i ];
                p.prev = p.value;
                if ( automatic( d ) == 0x10 )   // (distance)
                {
                    if ( m_listener_moved || e.moved )
                    {
                        const float dx = m_listener.pos[ 0 ] - e.pos[ 0 ], dy = m_listener.pos[ 1 ] - e.pos[ 1 ], dz = m_listener.pos[ 2 ] - e.pos[ 2 ];
                        const float dist = ( ev.mode & 0x40000u ) ? std::sqrt( e.pos[ 0 ] * e.pos[ 0 ] + e.pos[ 1 ] * e.pos[ 1 ] + e.pos[ 2 ] * e.pos[ 2 ] )
                                                                  : std::sqrt( dx * dx + dy * dy + dz * dz );
                        p.value = d.max != d.min ? std::fmin( std::fmax( ( dist - d.min ) / ( d.max - d.min ), 0.0f ), 1.0f ) : 0.0f;
                    }
                    continue;
                }
                if ( automatic( d ) != 0 ) continue;   // listener / event angle: not used by the data's envelopes
                if ( p.seeking )
                {
                    const float step = dt * 0.001f * d.seek_speed;
                    if ( p.value < p.target ) p.value = std::fmin( p.value + step, p.target );
                    else p.value = std::fmax( p.value - step, p.target );
                    if ( p.value == p.target ) p.seeking = false;
                }
                else if ( d.velocity != 0.0f )
                {
                    p.value += dt * 0.001f * d.velocity;
                    if ( p.value > 1.0f || p.value < 0.0f )
                    {
                        if ( d.flags & 8 ) p.value += p.value > 1.0f ? -1.0f : 1.0f;
                        else if ( d.flags & 6 ) p.value = std::fmin( std::fmax( p.value, 0.0f ), 1.0f );
                    }
                }
            }
        }

        // The automatic parameters (sub_10036410, at load): the NAME decides, the file's flags never carry it -
        // "(distance)" -> 0x10, "(listener angle)" -> 0x20, "(event angle)" -> 0x30.
        static std::uint32_t automatic( const fev_param_t& d )
        {
            if ( d.name == "(distance)" ) return 0x10;
            if ( d.name == "(listener angle)" ) return 0x20;
            if ( d.name == "(event angle)" ) return 0x30;
            return 0;
        }

        static float dsp_value( int type, std::uint32_t index, bool log_scale, float y )
        {
            float mn, mx;
            dsp_range( type, static_cast< int >( index ), mn, mx );
            const bool cutoff = index == 0 && ( type == k_dsp_highpass || type == k_dsp_lowpass || type == k_dsp_itlowpass || type == k_dsp_lowpass_simple );
            if ( log_scale && cutoff )
                return std::exp( ( std::log( mx ) - std::log( mn ) ) * y + std::log( mn ) );
            return ( mx - mn ) * y + mn;
        }

        static bool in_region( const fev_sound_t& rec, float v )
        {
            return ( rec.x <= v && v < rec.x + rec.width ) || ( v == 1.0f && rec.x <= v && v <= rec.x + rec.width );
        }

        float sound_fade( const fev_sound_t& rec, float v ) const   // complex sound fade over the layer parameter
        {
            const float w = rec.width;
            auto curve_in = [ ]( std::uint32_t type, float t ) {
                if ( type == 1 ) return t;
                if ( type == 2 ) return std::sqrt( t );
                return 3.0f * t * t - 2.0f * t * t * t;
            };
            if ( rec.fade_in > 0.0f && v < rec.x + w * rec.fade_in )
                return rec.volume * curve_in( rec.fade_in_type & 0xF, std::fmax( v - rec.x, 0.0f ) / ( w * rec.fade_in ) );
            if ( rec.fade_out > 0.0f && v > rec.x + w - w * rec.fade_out )
            {
                const float t = std::fmin( ( v - ( rec.x + w - w * rec.fade_out ) ) / ( w * rec.fade_out ), 1.0f );
                return rec.volume * curve_in( rec.fade_out_type & 0xF, 1.0f - t );
            }
            return rec.volume;
        }

        void event_update( instance_t& e, float dt )
        {
            const fev_event_t& ev = *e.tpl->ev;
            category_t* cat = category_of( *e.tpl );
            const bool paused = chain_paused( cat );
            const float step = paused ? 0.0f : dt;
            update_params( e, step );
            // event fade (sub_1001C7C0)
            float fade = 1.0f;
            if ( e.fade == 1 )
            {
                e.fade_left -= step;
                if ( e.fade_left <= 0.0f ) { e.fade = 0; e.vol_rand_live = false; }
                else fade = 1.0f - e.fade_left / ev.fade_in;
            }
            else if ( e.fade == 2 )
            {
                e.fade_left -= step;
                if ( e.fade_left <= 0.0f ) { event_stop( e, true, true ); return; }
                fade = e.fade_left / ev.fade_out;
            }
            const float group_vol = fade * ev.volume * e.user_volume * ( e.vol_rand_live ? e.vol_rand : 1.0f ) * chain_volume( cat );
            const float group_pitch = std::exp2( ( ev.pitch + e.pitch_offset ) * 4.0f );
            const bool complex = ( ev.type & 0x18 ) == 0x08;
            bool active_any = false;
            for ( std::size_t l = 0; l < ev.layers.size( ); ++l )
            {
                const fev_layer_t& L = ev.layers[ l ];
                const float lv = L.param < e.params.size( ) ? e.params[ L.param ].value : 0.0f;
                const float lprev = L.param < e.params.size( ) ? e.params[ L.param ].prev : 0.0f;
                // envelopes: volume (0x8) and pitch (0x10) multiply (sub_10022100). A named DSP envelope owns its effect
                // (sub_10026450); a plain one whose parent is that owner drives the effect's other parameter; values map
                // min + (max - min) y, or log for a cutoff (parameter 0 of the filters) when tail1 is set (sub_100269B0);
                // a disabled owner (bit 0) bypasses its effect. Applied when the layer's flag bit 1 is set.
                float env_vol = 1.0f, env_pitch = 1.0f;
                mixer_t::fx_desc_t fx[ 8 ];
                int fx_owner[ 8 ];
                int fx_n = 0;
                if ( complex )
                {
                    for ( std::size_t k = 0; k < L.envelopes.size( ); ++k )
                    {
                        const fev_envelope_t& env = L.envelopes[ k ];
                        const float x = env.tail0 < e.params.size( ) ? e.params[ env.tail0 ].value : 0.0f;
                        if ( !env.dsp.empty( ) )
                        {
                            const int type = dsp_type_of( env.dsp.c_str( ) );
                            if ( type == k_dsp_none || fx_n >= 8 || !( L.flags & 2 ) ) continue;
                            fx[ fx_n ] = { };
                            fx[ fx_n ].type = type;
                            fx[ fx_n ].bypass = ( env.flags & 1 ) != 0;
                            fx[ fx_n ].p[ env.param_index & 1 ] = dsp_value( type, env.param_index, env.tail1 != 0, envelope_y( env, x ) );
                            fx_owner[ fx_n++ ] = static_cast< int >( k );
                            continue;
                        }
                        if ( env.flags & 1 ) continue;
                        if ( env.flags & 0x8 ) env_vol *= envelope_y( env, x );
                        else if ( env.flags & 0x10 ) env_pitch *= std::exp2( 8.0f * envelope_y( env, x ) - 4.0f );
                        else if ( env.parent != 0xFFFFFFFFu )
                            for ( int j = 0; j < fx_n; ++j )
                                if ( fx_owner[ j ] == static_cast< int >( env.parent ) )
                                    fx[ j ].p[ env.param_index & 1 ] = dsp_value( fx[ j ].type, env.param_index, env.tail1 != 0, envelope_y( env, x ) );
                    }
                }
                for ( std::size_t s = 0; s < L.sounds.size( ); ++s )
                {
                    const fev_sound_t& rec = L.sounds[ s ];
                    es_t& x = e.es[ l ][ s ];
                    const std::uint8_t* dd = def_dd( e, rec.def );
                    const bool inside = !complex || L.param == 0xFFFF || in_region( rec, lv );
                    const bool swept = complex && L.param != 0xFFFF && !inside &&
                        ( ( lprev < rec.x && lv >= rec.x + rec.width ) || ( lprev >= rec.x + rec.width && lv < rec.x ) );
                    // retire finished children: SOUNDDEF_END, released
                    for ( std::size_t k = 0; k < x.children.size( ); )
                    {
                        child_t& c = x.children[ k ];
                        if ( mixer && !mixer->playing( c.voice ) )
                        {
                            mixer->stop( c.voice );
                            fire( e, k_cb_sounddef_end, def_name( e, rec.def ), nullptr );
                            x.children.erase( x.children.begin( ) + static_cast< std::ptrdiff_t >( k ) );
                            if ( !x.oneshot ) x.done = true;   // a finite loop ran out: not again until restart
                            continue;
                        }
                        ++k;
                    }
                    if ( !inside && !swept )
                    {
                        if ( x.in_region )
                        {
                            x.in_region = false;
                            x.timer = 0.0f;
                            x.played = x.done = false;
                            x.total = 0;
                            if ( dd && ( dd_u32( dd, dd_recalc ) & 3 ) == 1 ) x.reroll = true;
                            if ( !x.children.empty( ) ) fire( e, k_cb_sounddef_end, def_name( e, rec.def ), nullptr );
                            for ( child_t& c : x.children ) if ( mixer ) mixer->stop( c.voice );   // SUBSTITUTION: FMOD waits >= 20 ms at volume 0
                            x.children.clear( );
                        }
                        continue;
                    }
                    x.in_region = inside;
                    if ( x.oneshot )
                    {
                        const int tmin = dd ? static_cast< int >( dd_u32( dd, dd_tmin ) ) : 0, tmax = dd ? static_cast< int >( dd_u32( dd, dd_tmax ) ) : 0;
                        const int max_spawn = dd && dd_u32( dd, dd_maxspawn ) ? static_cast< int >( dd_u32( dd, dd_maxspawn ) ) : 1;
                        const int count = dd ? dd_u16( dd, dd_count ) : 0;
                        if ( tmax > 0 && tmin <= tmax && x.timer > 0.0f ) x.timer -= step * e.spawn_intensity;
                        bool go = !paused && static_cast< int >( x.children.size( ) ) < max_spawn && !( count && x.total >= count );
                        if ( go )
                        {
                            if ( tmax <= 0 || tmin > tmax ) { if ( x.done ) go = false; else x.done = true; }
                            else if ( x.timer > 0.0f ) go = false;
                            else
                            {
                                x.timer += static_cast< float >( tmin == tmax ? tmin : tmin + R( ) % ( tmax - tmin ) );
                                if ( x.timer <= 0.0f ) x.timer = static_cast< float >( tmin == tmax ? tmin : tmin + R( ) % ( tmax - tmin ) );
                            }
                        }
                        if ( go )
                        {
                            child_t c;
                            if ( play_channel( e, static_cast< int >( l ), static_cast< int >( s ), c, false ) )
                            {
                                x.children.push_back( c );
                                ++x.total;
                                x.played = true;
                                active_any = true;
                            }
                        }
                    }
                    else if ( x.children.empty( ) && !x.done && !paused )
                    {
                        child_t c;
                        if ( play_channel( e, static_cast< int >( l ), static_cast< int >( s ), c, true ) )
                        {
                            x.children.push_back( c );
                            x.played = true;
                        }
                    }
                    // push gains / pitch to every channel of this sound
                    const float sfade = complex ? sound_fade( rec, lv ) : rec.volume;
                    for ( child_t& c : x.children )
                    {
                        active_any = true;
                        if ( !mixer ) continue;
                        if ( c.delay > 0.0f && !paused )
                        {
                            if ( c.delay_fresh ) c.delay_fresh = false;
                            else c.delay -= dt;
                        }
                        const float vol = env_vol * sfade * c.sd_vol * group_vol;
                        float freq = c.sd_pitch * env_pitch;
                        if ( rec.autopitch )
                        {
                            const float pv = !e.params.empty( ) ? e.params[ ( rec.flags & 0x200 ) && L.param < e.params.size( ) ? L.param : 0 ].value : 0.0f;
                            const float ref = rec.autopitch_ref == 0.0f ? 1e-8f : rec.autopitch_ref;
                            freq = std::fmax( freq * ( ( pv / ref ) * ( 1.0f - rec.autopitch_zero ) + rec.autopitch_zero ), 0.0f );
                        }
                        // fmodex (fmodex.hxx): the 3D distance volume blended by the pan level, the whole clamped to 1
                        // (sub_100A4C70), then the speaker matrix (3D: sub_100A19E0; 2D at pan 0: sub_100A5610).
                        float m[ 4 ];
                        // the reverb's Direct (dry) / Room (wet) from the event's dB (sub_10014EC0 -> mB), applied by
                        // fmodex as 10^(mB / 2000) (sub_100A4610 / sub_100A4FE0)
                        const auto mb = []( float db ) { return db <= -60.0f ? -10000 : static_cast< int >( db * 100.0f + ( db >= 0.0f ? 0.5f : -0.5f ) ); };
                        float total = vol * std::pow( 10.0f, mb( ev.reverb_dry ) * 0.0005f );
                        float send = 0.0f;
                        if ( ev.mode & 0x10 )
                        {
                            const float p[ 3 ] = { e.pos[ 0 ] + c.offset[ 0 ], e.pos[ 1 ] + c.offset[ 1 ], e.pos[ 2 ] + c.offset[ 2 ] };
                            const float pl = ev.pan_level_3d;
                            const float dv = fmodex_distance_volume( m_listener, ev.mode, ev.min_distance, ev.max_distance, p );
                            total *= dv * pl + ( 1.0f - pl );
                            fmodex_levels_3d( m_listener, ev.mode, pl, ev.spread, p, c.channels, m );
                            // the wet send follows distance and the volumes, not the cone, pan level or Direct; 2D never sends
                            if ( m_reverb_in_use ) send = std::fmin( std::pow( 10.0f, mb( ev.reverb_wet ) * 0.0005f ) * dv * vol, 1.0f );
                        }
                        else
                            fmodex_levels_2d( c.channels, m );
                        total = std::fmin( std::fmax( total, -1.0f ), 1.0f );
                        mixer->set_send( c.voice, total > 0.0f ? send / total : 0.0f );
                        for ( float& k : m ) k *= total;
                        mixer->set( c.voice, m, freq * group_pitch );
                        if ( fx_n ) mixer->set_fx( c.voice, fx, fx_n );
                        c.last_gain = std::fmax( m[ 0 ] + m[ 1 ], m[ 2 ] + m[ 3 ] );
                        mixer->pause( c.voice, paused || c.delay > 0.0f );
                    }
                }
            }
            e.moved = false;
            // auto-stop: one-shot events with nothing played / playing this update (SPEC Q6)
            if ( e.auto_stop && !active_any )
                event_stop( e, true, true );
        }

        std::map< std::string, std::unique_ptr< project_t > > m_projects;
        std::vector< template_t > m_templates;
        std::map< std::string, int > m_by_path;
        std::set< std::string > m_missing;
        std::vector< std::string > m_groups;
        struct zone_t { bool used = true, active = true; float pos[ 3 ] = { }, mn = 0.0f, mx = 0.0f; reverb_props_t props; };
        std::vector< zone_t > m_reverbs;
        reverb_props_t m_ambient;
        reverb_props_t m_reverb_last{ };
        bool m_reverb_in_use = false;
        std::map< std::string, reverb_props_t > m_presets;
        category_t m_master;
        fmodex_listener_t m_listener;
        bool m_listener_moved = true;
        std::uint64_t m_clock = 0;
    };
}
