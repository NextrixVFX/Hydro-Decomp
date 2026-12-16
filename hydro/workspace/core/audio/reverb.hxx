#pragma once

// FMOD Ex's reverb as the game uses it (hydro-tools/audio/SPEC-reverb.md, addresses there): the presets are the Global
// project's reverb definitions (fev.hxx), the game's zones are FMOD 3D Reverb objects morphed every System::update by
// listener distance with the ambient preset filling the rest (sub_100CFB90), and the result drives one SFX-reverb DSP
// (aSfxDsp, sub_1007D780) fed by the 3D channels' sends and mixed into the output.
// SUBSTITUTIONS (flagged): delay-length changes switch at the block start instead of cross-fading over it (FMOD fades the
// old tap into the new); the wet send is taken after a voice's layer effects (FMOD's connection leaves the channel's own
// head, before its layer's ChannelGroup effects).

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace audio
{
    // FMOD Ex 4.x FMOD_REVERB_PROPERTIES; the default is FMOD_PRESET_OFF (sub_1002C570 / the game's fallback).
    struct reverb_props_t
    {
        int instance = 0, environment = -1;
        float env_diffusion = 1.0f;
        int room = -10000, room_hf = -10000, room_lf = 0;
        float decay_time = 1.0f, decay_hf_ratio = 1.0f, decay_lf_ratio = 1.0f;
        int reflections = -2602;
        float reflections_delay = 0.007f;
        int reverb = 200;
        float reverb_delay = 0.011f, modulation_time = 0.25f, modulation_depth = 0.0f;
        float hf_reference = 5000.0f, lf_reference = 250.0f, diffusion = 0.0f, density = 0.0f;
        std::uint32_t flags = 0x33F;
    };

    // ReverbI::setProperties's clamps (sub_100BA4A0).
    inline reverb_props_t reverb_clamp( reverb_props_t p )
    {
        const auto ci = []( int v, int lo, int hi ) { return v < lo ? lo : v > hi ? hi : v; };
        const auto cf = []( float v, float lo, float hi ) { return v < lo ? lo : v > hi ? hi : v; };
        p.instance = ci( p.instance, 0, 3 ); p.environment = ci( p.environment, -1, 25 );
        p.env_diffusion = cf( p.env_diffusion, 0.0f, 1.0f );
        p.room = ci( p.room, -10000, 0 ); p.room_hf = ci( p.room_hf, -10000, 0 ); p.room_lf = ci( p.room_lf, -10000, 0 );
        p.decay_time = cf( p.decay_time, 0.1f, 20.0f ); p.decay_hf_ratio = cf( p.decay_hf_ratio, 0.1f, 2.0f );
        p.decay_lf_ratio = cf( p.decay_lf_ratio, 0.1f, 2.0f );
        p.reflections = ci( p.reflections, -10000, 1000 ); p.reflections_delay = cf( p.reflections_delay, 0.0f, 0.3f );
        p.reverb = ci( p.reverb, -10000, 2000 ); p.reverb_delay = cf( p.reverb_delay, 0.0f, 0.1f );
        p.modulation_time = cf( p.modulation_time, 0.04f, 4.0f ); p.modulation_depth = cf( p.modulation_depth, 0.0f, 1.0f );
        p.hf_reference = cf( p.hf_reference, 1000.0f, 20000.0f ); p.lf_reference = cf( p.lf_reference, 20.0f, 1000.0f );
        p.diffusion = cf( p.diffusion, 0.0f, 100.0f ); p.density = cf( p.density, 0.0f, 100.0f );
        return p;
    }

    // ---- the morph (sub_100CFB90 / sub_100BAAB0 / sub_100BAC30 / sub_100BADF0) ----
    struct reverb_morph_t
    {
        float a[ 14 ] = { };
        float total = 0.0f;

        void accumulate( const reverb_props_t& p, float w )
        {
            a[ 1 ] += std::exp( p.room * 0.002f ) * w; a[ 2 ] += std::exp( p.room_hf * 0.002f ) * w; a[ 3 ] += std::exp( p.room_lf * 0.002f ) * w;
            a[ 4 ] += p.decay_time * w; a[ 5 ] += p.decay_hf_ratio * w;
            a[ 6 ] += std::exp( p.reflections * 0.002f ) * w; a[ 7 ] += p.reflections_delay * w;
            a[ 8 ] += std::exp( p.reverb * 0.002f ) * w; a[ 9 ] += p.reverb_delay * w;
            a[ 12 ] += p.diffusion * w; a[ 13 ] += p.density * w;
            a[ 10 ] += ( p.hf_reference > 0.0f ? std::log( p.hf_reference ) : 0.0f ) * w;
            a[ 11 ] += ( p.lf_reference > 0.0f ? std::log( p.lf_reference ) : 0.0f ) * w;
        }

        reverb_props_t average( float s ) const
        {
            reverb_props_t o;
            std::memset( &o, 0, sizeof( o ) );
            const auto mb = []( float x ) { return x > 0.0f ? static_cast< int >( std::log( x ) * 500.0f + 0.5f ) : -10000; };
            o.room = mb( a[ 1 ] * s ); o.room_hf = mb( a[ 2 ] * s ); o.room_lf = mb( a[ 3 ] * s );
            o.decay_time = a[ 4 ] * s; o.decay_hf_ratio = a[ 5 ] * s;
            o.reflections = mb( a[ 6 ] * s ); o.reflections_delay = a[ 7 ] * s;
            o.reverb = mb( a[ 8 ] * s ); o.reverb_delay = a[ 9 ] * s;
            o.diffusion = a[ 12 ] * s; o.density = a[ 13 ] * s;
            o.hf_reference = std::exp( a[ 10 ] * s ); o.lf_reference = std::exp( a[ 11 ] * s );
            return o;
        }
    };

    // distanceWeights 0x100BAAB0: 1 inside min, linear to 0 at max.
    inline float reverb_weight( const float* listener, const float* pos, float mn, float mx )
    {
        const float dx = listener[ 0 ] - pos[ 0 ], dy = listener[ 1 ] - pos[ 1 ], dz = listener[ 2 ] - pos[ 2 ];
        const float d = std::sqrt( dy * dy + dx * dx + dz * dz );
        if ( mn > mx ) mn = mx;
        const float range = mx - mn;
        if ( d <= mn ) return 1.0f;
        if ( d >= mx ) return 0.0f;
        if ( range <= 0.0f ) return 1.0f;
        return 1.0f - ( d - mn ) / range;
    }

    // ---- the SFX reverb DSP (D.1 - D.4) ----
    struct sfx_reverb_t
    {
        float fs = 48000.0f;
        reverb_props_t cur;       // the parameters as last applied
        bool made = false;

        // ramped coefficients: { previous, current, ramping }
        struct ramp_t { float prev = 0.0f, cur = 0.0f, target = 0.0f; bool on = false;
                        void begin( ) { if ( target == cur ) { on = false; prev = cur; } else { prev = cur; cur = target; on = true; } }
                        float at( unsigned n, unsigned len ) const { return on ? ( ( len - n ) * prev + n * cur ) / len : cur; } };
        ramp_t a, g_er, g_late, t, cos_n, g[ 8 ], A[ 8 ];
        float h1 = 0.0f, h2 = 0.0f;
        bool lf_on = false;
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        int d_er = 1, d_l[ 8 ] = { }, len[ 8 ] = { }, len2[ 8 ] = { };
        float L[ 8 ] = { };                   // line lengths in seconds
        std::vector< float > main, er_line, ap[ 2 ], line[ 8 ];
        int main_w = 0, er_w = 0, ap_w[ 2 ] = { }, line_w[ 8 ] = { };
        int ap_len[ 2 ] = { };
        float s[ 8 ] = { };
        int er_tap[ 8 ] = { };

        static int pow2_above( int n ) { int p = 1; while ( p <= n ) p <<= 1; return p; }

        void create( float rate )
        {
            fs = rate;
            main.assign( static_cast< std::size_t >( pow2_above( static_cast< int >( fs * 0.5f ) ) ), 0.0f );
            for ( int k = 1; k < 8; ++k ) er_tap[ k ] = static_cast< int >( fs * 0.005f * std::pow( 1.59f, static_cast< float >( k - 1 ) ) );
            er_line.assign( static_cast< std::size_t >( pow2_above( er_tap[ 7 ] ) ), 0.0f );
            ap_len[ 0 ] = static_cast< int >( 0.0059f * fs ); ap_len[ 1 ] = static_cast< int >( 0.0077f * fs );
            for ( int k = 0; k < 2; ++k ) ap[ k ].assign( static_cast< std::size_t >( pow2_above( ap_len[ k ] ) ), 0.0f );
            for ( int i = 0; i < 8; ++i )
            {
                len2[ i ] = static_cast< int >( fs * 0.0015f * std::pow( 1.47f, static_cast< float >( i ) ) + 0.5f );
                line[ i ].assign( static_cast< std::size_t >( pow2_above( static_cast< int >( 0.061f * std::pow( 1.32f, static_cast< float >( i ) ) * fs ) + 1 ) ), 0.0f );
            }
            // the create's own defaults (sub_1007C8D0), then every recompute on PRESET_OFF-like values
            for ( int i = 0; i < 8; ++i ) { g[ i ].cur = g[ i ].prev = 0.32f; A[ i ].cur = A[ i ].prev = 0.4f; }
            a.cur = a.prev = 0.98f; cos_n.cur = cos_n.prev = 0.25f;
            reverb_props_t init;
            init.room = -10000; init.room_hf = -10000; init.decay_time = 1.0f; init.decay_hf_ratio = 1.0f; init.reflections = -2602;
            init.reflections_delay = 0.007f; init.reverb = 200; init.reverb_delay = 0.011f; init.diffusion = 0.0f; init.density = 0.0f;
            init.hf_reference = 5000.0f; init.room_lf = 0; init.lf_reference = 250.0f;
            made = true;
            apply( init, true );
        }

        float onepole( float gg, float f ) const   // sub_10075920
        {
            if ( gg >= 1.0f ) return 0.0f;
            const float w = 6.2831855f * f / fs, aa = gg * gg, b = 2.0f * ( 1.0f - std::cos( w ) * aa );
            float D = b * b - 4.0f * ( aa - 1.0f ) * ( aa - 1.0f );
            if ( D < 0.0f ) D = 0.0f;
            const float c = ( std::sqrt( D ) - b ) / ( 2.0f * ( aa - 1.0f ) );
            return c < 0.0f ? 0.0f : ( c > 0.99f ? 0.99f : c );
        }

        // The DSP parameters 1 .. 13 (only changed ones are sent in FMOD; recomputing all here gives the same targets).
        void apply( const reverb_props_t& p, bool all = false )
        {
            const bool density = all || p.density != cur.density, delays = all || p.reflections_delay != cur.reflections_delay || p.reverb_delay != cur.reverb_delay;
            cur = p;
            if ( density )
            {
                float x = 0.1f + 0.9f * std::pow( cur.density / 100.0f, 3.0f );
                x = x < 0.1f ? 0.1f : x > 1.0f ? 1.0f : x;
                for ( int i = 0; i < 8; ++i )
                {
                    L[ i ] = 0.061f * x * std::pow( 1.32f, static_cast< float >( i ) );
                    len[ i ] = static_cast< int >( L[ i ] * fs + 0.5f );
                }
            }
            if ( delays )
            {
                d_er = static_cast< int >( fs * cur.reflections_delay ); if ( d_er < 1 ) d_er = 1;
                const float base = cur.reflections_delay + cur.reverb_delay;
                d_l[ 0 ] = static_cast< int >( fs * base ); if ( d_l[ 0 ] < 1 ) d_l[ 0 ] = 1;
                for ( int k = 0; k < 7; ++k ) d_l[ k + 1 ] = static_cast< int >( fs * ( base + 0.0187f * std::pow( 1.29f, static_cast< float >( k ) ) ) );
            }
            // Room HF -> the input one-pole (sub_10075870)
            const float ghf = std::pow( 10.0f, cur.room_hf * 0.01f * 0.5f * 0.05f );
            a.target = 1.0f - onepole( ghf, cur.hf_reference );
            // Decay (sub_10075B70)
            const float decay = cur.decay_time < 0.1f ? 0.1f : cur.decay_time > 10000.0f ? 10000.0f : cur.decay_time;
            float m = 0.0f;
            for ( int i = 0; i < 8; ++i )
            {
                g[ i ].target = std::pow( 10.0f, ( -60.0f / decay * L[ i ] ) * 0.05f );
                const float gh = std::pow( 10.0f, ( ( -60.0f / ( cur.decay_hf_ratio * decay ) ) * L[ i ] - ( -60.0f / decay ) * L[ i ] ) * 0.05f );
                A[ i ].target = 1.0f - onepole( gh, cur.hf_reference );
                m += g[ i ].target * g[ i ].target;
            }
            m /= 8.0f;
            // Room + Reflections / Room + Reverb (sub_10075D90 / sub_10075EC0)
            g_er.target = std::sqrt( 0.125f ) * std::pow( 10.0f, ( cur.room + cur.reflections ) * 0.01f * 0.05f );
            float G = std::pow( 10.0f, ( cur.room + cur.reverb ) * 0.01f * 0.05f );
            const float v = m == 1.0f ? 1.0f : m / ( 1.0f - m ) + 1.0f;
            if ( v > 0.0f ) G /= std::sqrt( v );
            g_late.target = static_cast< float >( std::sqrt( 0.125 ) ) * G;
            // Diffusion (sub_10076090)
            const float th = cur.diffusion * 0.01f * 3.1415927f * 0.25f;
            t.target = std::tan( th );
            cos_n.target = std::pow( std::cos( th ), 3.0f );
            // Room LF shelf (sub_10075A10)
            const float db = cur.room_lf * 0.01f;
            lf_on = db != 0.0f;
            if ( lf_on )
            {
                const float K = std::tan( 3.1415927f * cur.lf_reference / fs ), V = std::exp( db * 0.057564627f ), K2 = K / V;
                const float n = 1.0f / ( 1.0f + 1.4142135f * K2 + K2 * K2 );
                b0 = ( 1.0f + 1.4142135f * K + K * K ) * n; b1 = 2.0f * ( K * K - 1.0f ) * n; b2 = ( 1.0f - 1.4142135f * K + K * K ) * n;
                a1 = -2.0f * ( K2 * K2 - 1.0f ) * n; a2 = -( 1.0f - 1.4142135f * K2 + K2 * K2 ) * n;
            }
        }

        static float tap( const std::vector< float >& b, int w, int n ) { return b[ static_cast< std::size_t >( ( w + n - 1 ) & static_cast< int >( b.size( ) - 1 ) ) ]; }

        // `in` = the mono sum of the send bus (D.1: input channels summed, no scaling); stereo wet added to `out`.
        void process( const float* in, float* out, unsigned frames )
        {
            if ( !made || frames == 0 ) return;
            a.begin( ); g_er.begin( ); g_late.begin( ); t.begin( ); cos_n.begin( );
            for ( int i = 0; i < 8; ++i ) { g[ i ].begin( ); A[ i ].begin( ); }
            const int mm = static_cast< int >( main.size( ) - 1 ), em = static_cast< int >( er_line.size( ) - 1 );
            for ( unsigned n = 0; n < frames; ++n )
            {
                const float x = in[ n ] + ( ( n & 1 ) ? -1e-15f : 1e-15f );
                const float ka = a.at( n, frames );
                h1 += ka * ( x - h1 );
                h2 += ka * ( h1 - h2 );
                float y = h2;
                if ( lf_on ) { const float yy = b0 * y + z1; z1 = b1 * y + z2 + a1 * yy; z2 = b2 * y + a2 * yy; y = yy; }
                main_w = ( main_w - 1 ) & mm;
                main[ static_cast< std::size_t >( main_w ) ] = y;
                // early reflections
                float er = tap( main, main_w, d_er ) * g_er.at( n, frames );
                for ( int k = 0; k < 2; ++k )
                {
                    const int am = static_cast< int >( ap[ k ].size( ) - 1 );
                    ap_w[ k ] = ( ap_w[ k ] - 1 ) & am;
                    const float d = ap[ k ][ static_cast< std::size_t >( ( ap_w[ k ] + ap_len[ k ] - 1 ) & am ) ] - 0.63f * er;
                    ap[ k ][ static_cast< std::size_t >( ap_w[ k ] ) ] = 0.63f * d + er;
                    er = d;
                }
                er_w = ( er_w - 1 ) & em;
                er_line[ static_cast< std::size_t >( er_w ) ] = er;
                float e[ 8 ];
                e[ 0 ] = er;
                for ( int k = 1; k < 8; ++k ) e[ k ] = tap( er_line, er_w, er_tap[ k ] );
                // the late FDN
                const float gl = g_late.at( n, frames ), cn = cos_n.at( n, frames ), tt = t.at( n, frames );
                for ( int i = 0; i < 8; ++i )
                {
                    const int lm = static_cast< int >( line[ i ].size( ) - 1 );
                    line_w[ i ] = ( line_w[ i ] - 1 ) & lm;
                    const float in_i = tap( main, main_w, d_l[ i ] ) * gl;
                    const float fb = line[ i ][ static_cast< std::size_t >( ( line_w[ i ] + len[ i ] - 1 ) & lm ) ] * g[ i ].at( n, frames );
                    const float v = cn * ( fb + in_i );
                    const float Ai = A[ i ].at( n, frames );
                    s[ i ] = Ai * v + ( 1.0f - Ai ) * s[ i ];
                }
                float B[ 24 ];
                B[ 0 ] = s[ 0 ] + tt * s[ 1 ]; B[ 1 ] = s[ 1 ] - tt * s[ 0 ]; B[ 2 ] = s[ 2 ] + tt * s[ 3 ]; B[ 3 ] = s[ 3 ] - tt * s[ 2 ];
                B[ 4 ] = s[ 4 ] + tt * s[ 5 ]; B[ 5 ] = s[ 5 ] - tt * s[ 4 ]; B[ 6 ] = s[ 6 ] + tt * s[ 7 ]; B[ 7 ] = s[ 7 ] - tt * s[ 6 ];
                B[ 8 ] = B[ 0 ] + tt * B[ 2 ]; B[ 9 ] = B[ 1 ] + tt * B[ 3 ]; B[ 10 ] = B[ 2 ] - tt * B[ 0 ]; B[ 11 ] = B[ 3 ] - tt * B[ 1 ];
                B[ 12 ] = B[ 4 ] + tt * B[ 6 ]; B[ 13 ] = B[ 5 ] + tt * B[ 7 ]; B[ 14 ] = B[ 6 ] - tt * B[ 4 ]; B[ 15 ] = B[ 7 ] - tt * B[ 5 ];
                B[ 16 ] = B[ 8 ] + tt * B[ 12 ]; B[ 17 ] = B[ 9 ] + tt * B[ 13 ]; B[ 18 ] = B[ 10 ] + tt * B[ 14 ]; B[ 19 ] = B[ 11 ] + tt * B[ 15 ];
                B[ 20 ] = B[ 12 ] - tt * B[ 8 ]; B[ 21 ] = B[ 13 ] - tt * B[ 9 ]; B[ 22 ] = B[ 14 ] - tt * B[ 10 ]; B[ 23 ] = B[ 15 ] - tt * B[ 11 ];
                for ( int i = 0; i < 7; ++i ) line[ i ][ static_cast< std::size_t >( line_w[ i ] ) ] = B[ 17 + i ];
                line[ 7 ][ static_cast< std::size_t >( line_w[ 7 ] ) ] = B[ 16 ];
                // stereo: channel 0 takes taps / lines 0, 2, 4, 6; channel 1 takes 1, 3, 5, 7
                for ( int ch = 0; ch < 2; ++ch )
                {
                    float o = 0.0f;
                    for ( int j = 0; j < 4; ++j )
                    {
                        const int k = ch + 2 * j;
                        o += e[ k ] + tap( line[ k ], line_w[ k ], len2[ k ] );
                    }
                    out[ 2 * n + ch ] += o;
                }
            }
        }
    };
}
