#pragma once

// FMOD Designer event projects (VuAudioProjectAsset): a u32 size, then RIFF "FEV " version 0x00450000 with LIST PROJ
// holding OBCT, PROP, LGCY (the event data), EPRP (envelope points), STRR (the string table), LANG.
//
// The LGCY record order and field sizes are vgmstream's fsb_fev.h parse_fev_main (its v0x45 branches; it credits
// FMOD::EventSystemI::load). hydro-tools/audio/fev.py is the same parser in Python and consumes all 13 of the pack's
// projects exactly up to their (empty) composition chunk; this file is its port.

#include <workspace/core/audio/reverb.hxx>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace audio
{
    struct fev_point_t
    {
        float x = 0.0f, y = 0.0f;
        std::uint32_t flags = 0;
    };

    struct fev_envelope_t
    {
        std::uint32_t parent = 0;
        std::string dsp;                       // "" = a built-in property of the sound
        std::uint32_t param_index = 0;         // the DSP / property parameter
        std::uint32_t flags = 0, flags2 = 0;
        std::vector< fev_point_t > points;
        std::uint32_t tail0 = 0, tail1 = 0;    // tail0: the event parameter driving it
    };

    struct fev_sound_t
    {
        std::uint16_t def = 0;                 // the sound definition's index
        float x = 0.0f, width = 0.0f;
        std::uint32_t flags2 = 0, flags = 0, loop_count = 0, autopitch = 0;
        float autopitch_ref = 0.0f, autopitch_zero = 0.0f, fine_tune = 0.0f, volume = 0.0f, fade_in = 0.0f, fade_out = 0.0f;
        std::uint32_t fade_in_type = 0, fade_out_type = 0;
    };

    struct fev_layer_t
    {
        std::uint16_t flags = 0, priority = 0, param = 0xFFFF;
        std::vector< fev_sound_t > sounds;
        std::vector< fev_envelope_t > envelopes;
    };

    struct fev_param_t
    {
        std::string name;
        float velocity = 0.0f, min = 0.0f, max = 0.0f;
        std::uint32_t flags = 0;
        float seek_speed = 0.0f;
        std::uint32_t envelopes = 0;
        std::vector< float > sustain;
    };

    struct fev_event_t
    {
        std::uint32_t type = 0;                // 0x08 complex, 0x10 simple (bits 0x18)
        std::string name, path;                // path = "Project/group/.../name", as getEvent is asked
        float volume = 1.0f, pitch = 0.0f, pitch_rand = 0.0f, volume_rand = 0.0f;
        std::uint32_t priority = 0, max_playbacks = 0, steal_priority = 0, mode = 0;
        float min_distance = 0.0f, max_distance = 0.0f, distance_filter = 0.0f, distance_center = 0.0f;
        std::uint32_t flags = 0;
        float speaker[ 8 ] = { };
        float cone_inside = 0.0f, cone_outside = 0.0f, cone_volume = 0.0f;
        std::uint32_t max_playbacks_flags = 0;
        float doppler = 0.0f, reverb_dry = 0.0f, reverb_wet = 0.0f, spread = 0.0f;
        std::uint32_t fade_in = 0, fade_out = 0;
        float spawn_intensity = 0.0f, spawn_intensity_rand = 0.0f, pan_level_3d = 0.0f, pos_rand_min = 0.0f, pos_rand_max = 0.0f;
        std::uint32_t simple_flags = 0;
        std::vector< fev_layer_t > layers;
        std::vector< fev_param_t > params;
        std::vector< std::string > categories;
    };

    struct fev_entry_t
    {
        std::uint32_t type = 0, weight = 0;    // 0 wavetable, 1 oscillator, 2 null, 3 programmer
        std::string stream;
        std::uint32_t bank = 0, index = 0, length_ms = 0;
    };

    struct fev_def_t
    {
        std::string name;
        std::uint32_t defdef = 0;              // index into fev_project_t::defdefs
        std::vector< fev_entry_t > entries;
    };

    struct fev_category_t
    {
        std::string name;
        float volume = 1.0f, pitch = 0.0f;
        std::uint32_t max_playbacks = 0, max_playbacks_flags = 0;
        std::vector< fev_category_t > children;
    };

    struct fev_project_t
    {
        std::string name;
        std::vector< std::string > banks;
        fev_category_t category;
        std::vector< fev_event_t > events;     // every event, flattened, path set
        std::vector< std::array< std::uint8_t, 74 > > defdefs;
        std::vector< fev_def_t > defs;
        std::vector< fev_point_t > points;     // EPRP
        std::vector< std::pair< std::string, reverb_props_t > > reverbs;   // the reverb definitions (presets)
    };

    struct fev_reader_t
    {
        const std::uint8_t* p = nullptr;
        std::size_t n = 0, o = 0;
        bool ok = true;

        bool need( std::size_t k ) { if ( o + k > n ) ok = false; return ok; }
        std::uint32_t u32( ) { if ( !need( 4 ) ) return 0; std::uint32_t v; std::memcpy( &v, p + o, 4 ); o += 4; return v; }
        std::uint16_t u16( ) { if ( !need( 2 ) ) return 0; std::uint16_t v; std::memcpy( &v, p + o, 2 ); o += 2; return v; }
        float f32( ) { if ( !need( 4 ) ) return 0.0f; float v; std::memcpy( &v, p + o, 4 ); o += 4; return v; }
        void skip( std::size_t k ) { if ( need( k ) ) o += k; }
        std::string str( )
        {
            const std::uint32_t k = u32( );
            if ( !ok || !need( k ) ) return { };
            std::string s = k ? std::string( reinterpret_cast< const char* >( p + o ), k - 1 ) : std::string( );
            o += k;
            return s;
        }
    };

    namespace fev_detail
    {
        inline void properties( fev_reader_t& r )
        {
            const std::uint32_t n = r.u32( );
            for ( std::uint32_t i = 0; i < n && r.ok; ++i )
            {
                r.str( );
                const std::uint32_t t = r.u32( );
                if ( t == 2 ) r.str( ); else r.skip( 4 );
            }
        }

        inline void category( fev_reader_t& r, fev_category_t& c, int depth )
        {
            c.name = r.str( );
            c.volume = r.f32( );
            c.pitch = r.f32( );
            c.max_playbacks = r.u32( );
            c.max_playbacks_flags = r.u32( );
            const std::uint32_t n = r.u32( );
            if ( n > 1000 || depth > 32 ) { r.ok = false; return; }
            c.children.resize( n );
            for ( auto& k : c.children )
                if ( r.ok ) category( r, k, depth + 1 );
        }

        inline void sound( fev_reader_t& r, fev_sound_t& s )
        {
            s.def = r.u16( );
            s.x = r.f32( ); s.width = r.f32( );
            s.flags2 = r.u32( ); s.flags = r.u32( ); s.loop_count = r.u32( ); s.autopitch = r.u32( );
            s.autopitch_ref = r.f32( ); s.autopitch_zero = r.f32( ); s.fine_tune = r.f32( ); s.volume = r.f32( );
            s.fade_in = r.f32( ); s.fade_out = r.f32( );
            s.fade_in_type = r.u32( ); s.fade_out_type = r.u32( );
        }

        inline void envelope( fev_reader_t& r, fev_envelope_t& e, const std::vector< fev_point_t >& pts )
        {
            e.parent = r.u32( );
            e.dsp = r.str( );
            e.param_index = r.u32( );
            e.flags = r.u32( );
            e.flags2 = r.u32( );
            const std::uint32_t n = r.u32( );
            if ( n > 4096 ) { r.ok = false; return; }
            for ( std::uint32_t i = 0; i < n && r.ok; ++i )
            {
                const std::uint32_t k = r.u32( );
                e.points.push_back( k < pts.size( ) ? pts[ k ] : fev_point_t{ } );
            }
            e.tail0 = r.u32( );
            e.tail1 = r.u32( );
        }

        inline void event( fev_reader_t& r, fev_event_t& e, const std::vector< std::string >& S, const std::vector< fev_point_t >& pts )
        {
            auto name = [ & ]( ) { const std::uint32_t k = r.u32( ); return k < S.size( ) ? S[ k ] : std::string( ); };
            e.type = r.u32( );
            e.name = name( );
            r.skip( 16 );   // guid
            e.volume = r.f32( ); e.pitch = r.f32( ); e.pitch_rand = r.f32( ); e.volume_rand = r.f32( );
            e.priority = r.u32( ); e.max_playbacks = r.u32( ); e.steal_priority = r.u32( ); e.mode = r.u32( );
            e.min_distance = r.f32( ); e.max_distance = r.f32( ); e.distance_filter = r.f32( ); e.distance_center = r.f32( );
            e.flags = r.u32( );
            for ( float& s : e.speaker ) s = r.f32( );
            e.cone_inside = r.f32( ); e.cone_outside = r.f32( ); e.cone_volume = r.f32( );
            e.max_playbacks_flags = r.u32( );
            e.doppler = r.f32( ); e.reverb_dry = r.f32( ); e.reverb_wet = r.f32( ); e.spread = r.f32( );
            e.fade_in = r.u32( ); e.fade_out = r.u32( );
            e.spawn_intensity = r.f32( ); e.spawn_intensity_rand = r.f32( ); e.pan_level_3d = r.f32( );
            e.pos_rand_min = r.f32( ); e.pos_rand_max = r.f32( );
            const std::uint32_t kind = e.type & 0x18;
            if ( kind == 0x08 )
            {
                const std::uint32_t nl = r.u32( );
                if ( nl > 256 ) { r.ok = false; return; }
                e.layers.resize( nl );
                for ( fev_layer_t& L : e.layers )
                {
                    L.flags = r.u16( ); L.priority = r.u16( ); L.param = r.u16( );
                    const std::uint16_t ns = r.u16( ), ne = r.u16( );
                    L.sounds.resize( ns );
                    for ( auto& s : L.sounds ) if ( r.ok ) sound( r, s );
                    L.envelopes.resize( ne );
                    for ( auto& v : L.envelopes ) if ( r.ok ) envelope( r, v, pts );
                    if ( !r.ok ) return;
                }
                const std::uint32_t np = r.u32( );
                if ( np > 256 ) { r.ok = false; return; }
                e.params.resize( np );
                for ( fev_param_t& p : e.params )
                {
                    p.name = name( );
                    p.velocity = r.f32( ); p.min = r.f32( ); p.max = r.f32( ); p.flags = r.u32( );
                    p.seek_speed = r.f32( ); p.envelopes = r.u32( );
                    const std::uint32_t k = r.u32( );
                    if ( k > 256 ) { r.ok = false; return; }
                    for ( std::uint32_t i = 0; i < k; ++i ) p.sustain.push_back( r.f32( ) );
                }
                properties( r );
            }
            else if ( kind == 0x10 )
            {
                e.simple_flags = r.u32( );
                e.layers.resize( 1 );
                e.layers[ 0 ].sounds.resize( 1 );
                sound( r, e.layers[ 0 ].sounds[ 0 ] );
            }
            else
            {
                r.ok = false;
                return;
            }
            const std::uint32_t nc = r.u32( );
            if ( nc > 64 ) { r.ok = false; return; }
            for ( std::uint32_t i = 0; i < nc; ++i ) e.categories.push_back( r.str( ) );
        }

        inline void group( fev_reader_t& r, fev_project_t& p, const std::string& prefix, const std::vector< std::string >& S, int depth )
        {
            const std::uint32_t k = r.u32( );
            const std::string path = prefix + ( k < S.size( ) ? S[ k ] : std::string( ) ) + "/";
            properties( r );
            const std::uint32_t ng = r.u32( ), ne = r.u32( );
            if ( ng > 4096 || ne > 4096 || depth > 32 ) { r.ok = false; return; }
            for ( std::uint32_t i = 0; i < ng && r.ok; ++i )
                group( r, p, path, S, depth + 1 );
            for ( std::uint32_t i = 0; i < ne && r.ok; ++i )
            {
                fev_event_t e;
                event( r, e, S, p.points );
                e.path = path + e.name;
                p.events.push_back( std::move( e ) );
            }
        }
    }

    // `asset` = the VuAudioProjectAsset bytes. Answers false on any record that does not fit.
    inline bool fev_parse( const std::vector< std::uint8_t >& asset, const std::string& project, fev_project_t& out )
    {
        const std::uint8_t* b = asset.data( );
        std::size_t n = asset.size( );
        if ( n >= 8 && std::memcmp( b + 4, "RIFF", 4 ) == 0 ) { b += 4; n -= 4; }
        if ( n < 12 || std::memcmp( b, "RIFF", 4 ) != 0 || std::memcmp( b + 8, "FEV ", 4 ) != 0 )
            return false;
        const std::uint8_t *lgcy = nullptr, *eprp = nullptr, *strr = nullptr;
        std::size_t lgcy_n = 0, eprp_n = 0, strr_n = 0;
        std::uint32_t version = 0;
        // Flat walk: RIFF / LIST descend, every other chunk is a leaf.
        std::vector< std::pair< std::size_t, std::size_t > > stack{ { 12, n } };
        while ( !stack.empty( ) )
        {
            auto [ o, end ] = stack.back( );
            stack.pop_back( );
            while ( o + 8 <= end )
            {
                std::uint32_t size;
                std::memcpy( &size, b + o + 4, 4 );
                if ( o + 8 + size > end ) return false;
                const char* id = reinterpret_cast< const char* >( b + o );
                if ( std::memcmp( id, "LIST", 4 ) == 0 )
                {
                    stack.push_back( { o + 8 + size + ( size & 1 ), end } );
                    end = o + 8 + size;
                    o += 12;
                    continue;
                }
                if ( std::memcmp( id, "FMT ", 4 ) == 0 && size >= 4 ) std::memcpy( &version, b + o + 8, 4 );
                if ( std::memcmp( id, "LGCY", 4 ) == 0 ) { lgcy = b + o + 8; lgcy_n = size; }
                if ( std::memcmp( id, "EPRP", 4 ) == 0 ) { eprp = b + o + 8; eprp_n = size; }
                if ( std::memcmp( id, "STRR", 4 ) == 0 ) { strr = b + o + 8; strr_n = size; }
                o += 8 + size + ( size & 1 );
            }
        }
        if ( version != 0x00450000u || !lgcy || !strr )
            return false;
        // STRR: count, offsets[count], then the zero-terminated strings.
        std::vector< std::string > S;
        {
            std::uint32_t count;
            std::memcpy( &count, strr, 4 );
            const std::size_t buf = 4 + 4 * static_cast< std::size_t >( count );
            if ( buf > strr_n ) return false;
            for ( std::uint32_t i = 0; i < count; ++i )
            {
                std::uint32_t off;
                std::memcpy( &off, strr + 4 + 4 * i, 4 );
                std::size_t at = buf + off, e = at;
                while ( e < strr_n && strr[ e ] ) ++e;
                S.emplace_back( reinterpret_cast< const char* >( strr + ( at < strr_n ? at : strr_n ) ), e > at ? e - at : 0 );
            }
        }
        // EPRP: count, then (float x, float y, u32 flags) points.
        if ( eprp && eprp_n >= 4 )
        {
            std::uint32_t count;
            std::memcpy( &count, eprp, 4 );
            for ( std::uint32_t i = 0; i < count && 4 + 12 * ( i + 1 ) <= eprp_n; ++i )
            {
                fev_point_t pt;
                std::memcpy( &pt.x, eprp + 4 + 12 * i, 4 );
                std::memcpy( &pt.y, eprp + 8 + 12 * i, 4 );
                std::memcpy( &pt.flags, eprp + 12 + 12 * i, 4 );
                out.points.push_back( pt );
            }
        }
        fev_reader_t r{ lgcy, lgcy_n, 0, true };
        r.skip( 8 );   // the sound-def pools
        out.name = r.str( );
        const std::uint32_t banks = r.u32( ), langs = r.u32( );
        if ( banks > 256 || langs > 32 ) return false;
        for ( std::uint32_t i = 0; i < banks && r.ok; ++i )
        {
            r.skip( 8 + 8 * langs + 4 * langs );   // mode, max streams, hash[langs], suffix index[langs]
            out.banks.push_back( r.str( ) );
        }
        fev_detail::category( r, out.category, 0 );
        const std::uint32_t groups = r.u32( );
        for ( std::uint32_t i = 0; i < groups && r.ok; ++i )
            fev_detail::group( r, out, project + "/", S, 0 );
        const std::uint32_t defdefs = r.u32( );
        for ( std::uint32_t i = 0; i < defdefs && r.ok; ++i )
        {
            if ( !r.need( 74 ) ) break;
            std::array< std::uint8_t, 74 > d;
            std::memcpy( d.data( ), r.p + r.o, 74 );
            r.o += 74;
            out.defdefs.push_back( d );
        }
        const std::uint32_t defs = r.u32( );
        for ( std::uint32_t i = 0; i < defs && r.ok; ++i )
        {
            fev_def_t d;
            const std::uint32_t k = r.u32( );
            d.name = k < S.size( ) ? S[ k ] : std::string( );
            d.defdef = r.u32( );
            const std::uint32_t ne = r.u32( );
            if ( ne > 4096 ) return false;
            for ( std::uint32_t j = 0; j < ne && r.ok; ++j )
            {
                fev_entry_t e;
                e.type = r.u32( );
                e.weight = r.u32( );
                if ( e.type == 0 ) { e.stream = r.str( ); e.bank = r.u32( ); e.index = r.u32( ); e.length_ms = r.u32( ); }
                else if ( e.type == 1 ) r.skip( 8 );
                d.entries.push_back( std::move( e ) );
            }
            out.defs.push_back( std::move( d ) );
        }
        // The reverb definitions (EventSystemI::load, version >= 0x1C0000): the name, then 33 words - Room, RoomHF, -,
        // DecayTime, DecayHFRatio, Reflections, ReflectionsDelay, Reverb, ReverbDelay, Diffusion, Density, HFReference,
        // RoomLF, LFReference, Instance, Environment, -, EnvDiffusion, RoomLF, DecayLFRatio, - x 8, ModulationTime,
        // ModulationDepth, -, LFReference, Flags (the second RoomLF / LFReference overwrite the first).
        const std::uint32_t reverbs = r.u32( );
        for ( std::uint32_t i = 0; i < reverbs && r.ok; ++i )
        {
            std::pair< std::string, reverb_props_t > d;
            d.first = r.str( );
            if ( !r.need( 132 ) ) break;
            std::uint32_t w[ 33 ];
            std::memcpy( w, r.p + r.o, 132 );
            r.o += 132;
            const auto f = [ & ]( int k ) { float v; std::memcpy( &v, &w[ k ], 4 ); return v; };
            const auto i32 = [ & ]( int k ) { return static_cast< int >( w[ k ] ); };
            reverb_props_t& q = d.second;
            q.room = i32( 0 ); q.room_hf = i32( 1 ); q.decay_time = f( 3 ); q.decay_hf_ratio = f( 4 );
            q.reflections = i32( 5 ); q.reflections_delay = f( 6 ); q.reverb = i32( 7 ); q.reverb_delay = f( 8 );
            q.diffusion = f( 9 ); q.density = f( 10 ); q.hf_reference = f( 11 ); q.room_lf = i32( 12 ); q.lf_reference = f( 13 );
            q.instance = i32( 14 ); q.environment = i32( 15 ); q.env_diffusion = f( 17 ); q.room_lf = i32( 18 );
            q.decay_lf_ratio = f( 19 ); q.modulation_time = f( 28 ); q.modulation_depth = f( 29 ); q.lf_reference = f( 31 );
            q.flags = w[ 32 ];
            out.reverbs.push_back( d );
        }
        return r.ok;
    }
}
