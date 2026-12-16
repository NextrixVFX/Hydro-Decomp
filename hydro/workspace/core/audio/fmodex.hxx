#pragma once

// The FMOD Ex 4.41 mixer rules the event runtime hands down to fmodexMetro.dll, recreated from its decompile
// (hydro-tools/audio/SPEC-fmodex.md; addresses are the DLL's). Stereo output (the constructor default; the device's
// real speaker mode is UNCONFIRMED), rolloff scale 1.0, and the game's EventSystem::init flags 0x82 (0x4F9210):
// FMOD_INIT_3D_RIGHTHANDED | FMOD_INIT_VOL0_BECOMES_VIRTUAL. The distance filter's DSPs exist only with init flags
// 0x8 / 0x10 / 0x200, so set3DDistanceFilter is inaudible here. Doppler is not applied (SUBSTITUTION, flagged).
//
// Levels are a 2 x 2 matrix: out[ L ] = in0 x m[ 0 ] + in1 x m[ 1 ], out[ R ] = in0 x m[ 2 ] + in1 x m[ 3 ] (a mono
// source has no in1).

#include <cmath>

namespace audio
{
    struct fmodex_listener_t
    {
        float pos[ 3 ] = { }, vel[ 3 ] = { };
        float forward[ 3 ] = { 0.0f, 0.0f, 1.0f }, up[ 3 ] = { 0.0f, 1.0f, 0.0f };
    };

    constexpr bool k_fmodex_right_handed = true;   // init flag 0x2

    // sub_100AB160: the rolloff models. Inside min = 1; beyond max the value at max is held.
    inline float fmodex_rolloff( float d, unsigned m, float mn, float mx )
    {
        if ( mn >= d ) return 1.0f;
        if ( d > mx ) d = mx;
        if ( m == 0x200000u || m == 0x400000u )
        {
            const float v = mx <= mn ? 1.0f : ( mx - d ) / ( mx - mn );
            return m == 0x200000u ? v : v * v;
        }
        if ( m == 0x4000000u || d <= 0.0f ) return 1.0f;
        return mn / d;   // log (0x100000) and no rolloff bit; rolloff scale 1.0
    }

    // sub_100AB220: the channel's distance volume (custom rolloff with no curve set - fmod_event never sets one - is 1).
    inline float fmodex_distance_volume( const fmodex_listener_t& l, unsigned mode, float mn, float mx, const float* p )
    {
        float rel[ 3 ] = { p[ 0 ] - l.pos[ 0 ], p[ 1 ] - l.pos[ 1 ], p[ 2 ] - l.pos[ 2 ] };
        if ( mode & 0x40000u ) { rel[ 0 ] = p[ 0 ]; rel[ 1 ] = p[ 1 ]; rel[ 2 ] = p[ 2 ]; }
        const float d = std::sqrt( rel[ 0 ] * rel[ 0 ] + rel[ 1 ] * rel[ 1 ] + rel[ 2 ] * rel[ 2 ] );
        float v = ( mode & 0x4000000u ) ? 1.0f : fmodex_rolloff( d, mode & 0x4700000u, mn, mx );
        return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
    }

    // sub_100A19E0's stereo pair law for one direction (x = the right component): constant power, 0.7071 at the centre;
    // straight above / below (x == y == 0) is sqrt(2) / 2 each.
    inline void fmodex_pair( float x, float y, float& gl, float& gr )
    {
        if ( x == 0.0f && y == 0.0f ) { gl = gr = 1.4142135f / 2.0f; return; }
        const float q = std::sqrt( 2.0f - x * x );
        gr = ( q + x ) * 0.5f;
        gl = ( q - x ) * 0.5f;
    }

    // 3D levels (sub_100CC360 listener basis, sub_100A19E0 panning, the 2D blend by pan level, §2e).
    inline void fmodex_levels_3d( const fmodex_listener_t& l, unsigned mode, float pan_level, float spread_degrees, const float* p,
                                  int channels, float* m )
    {
        m[ 0 ] = m[ 1 ] = m[ 2 ] = m[ 3 ] = 0.0f;
        if ( !( pan_level > 0.0f ) ) return;
        const float s = k_fmodex_right_handed ? -1.0f : 1.0f;
        const float Uz = l.up[ 2 ] * s, Fz = l.forward[ 2 ] * s;
        const float R[ 3 ] = { l.up[ 1 ] * Fz - l.forward[ 1 ] * Uz, l.forward[ 0 ] * Uz - l.up[ 0 ] * Fz, l.up[ 0 ] * l.forward[ 1 ] - l.forward[ 0 ] * l.up[ 1 ] };
        float dir[ 3 ] = { p[ 0 ] - l.pos[ 0 ], p[ 1 ] - l.pos[ 1 ], ( p[ 2 ] - l.pos[ 2 ] ) * s };
        float F[ 3 ] = { l.forward[ 0 ], l.forward[ 1 ], Fz };
        if ( mode & 0x40000u )
        {
            dir[ 0 ] = p[ 0 ]; dir[ 1 ] = p[ 1 ]; dir[ 2 ] = p[ 2 ] * s;
            F[ 0 ] = 0.0f; F[ 1 ] = 0.0f; F[ 2 ] = 1.0f;
        }
        const float len = std::sqrt( dir[ 0 ] * dir[ 0 ] + dir[ 1 ] * dir[ 1 ] + dir[ 2 ] * dir[ 2 ] );
        if ( len > 0.0f ) { dir[ 0 ] /= len; dir[ 1 ] /= len; dir[ 2 ] /= len; }
        else dir[ 0 ] = dir[ 1 ] = dir[ 2 ] = 0.0f;
        const float* r = ( mode & 0x40000u ) ? nullptr : R;
        float x = r ? dir[ 0 ] * r[ 0 ] + dir[ 1 ] * r[ 1 ] + dir[ 2 ] * r[ 2 ] : dir[ 0 ];
        float y = dir[ 0 ] * F[ 0 ] + dir[ 1 ] * F[ 1 ] + dir[ 2 ] * F[ 2 ];
        x = x < -1.0f ? -1.0f : x > 1.0f ? 1.0f : x;
        y = y < -1.0f ? -1.0f : y > 1.0f ? 1.0f : y;
        const float spread = spread_degrees * 3.1415927f * 0.0055555557f;
        const bool split = spread != 0.0f && channels == 1;
        const int n = split ? 2 : channels;
        float lvl[ 2 ][ 2 ] = { };   // [speaker L/R][input]
        for ( int i = 0; i < n && i < 2; ++i )
        {
            float xi = x, yi = y;
            if ( spread != 0.0f && n > 1 )
            {
                const float k = 2.0f * i / ( n - 1 ) - 1.0f, th = k * -0.5f * spread;
                const float c = std::cos( th ), sn = std::sin( th );
                xi = c * x - sn * y;
                yi = c * y + sn * x;
            }
            fmodex_pair( xi, yi, lvl[ 0 ][ i ], lvl[ 1 ][ i ] );
        }
        if ( channels == 1 && !split )
        {
            // mono, no spread: blended with the 2D pan-0 levels sqrt(0.5) when PL < 1
            const float c2d = 0.70710677f;
            m[ 0 ] = pan_level < 1.0f ? c2d * ( 1.0f - pan_level ) + lvl[ 0 ][ 0 ] * pan_level : lvl[ 0 ][ 0 ];
            m[ 2 ] = pan_level < 1.0f ? c2d * ( 1.0f - pan_level ) + lvl[ 1 ][ 0 ] * pan_level : lvl[ 1 ][ 0 ];
            return;
        }
        if ( split )
        {
            // mono with spread: each speaker's level = the two split inputs' mean, as one input (2D mono = sqrt(0.5))
            const float l0 = ( lvl[ 0 ][ 0 ] + lvl[ 0 ][ 1 ] ) * 0.5f, r0 = ( lvl[ 1 ][ 0 ] + lvl[ 1 ][ 1 ] ) * 0.5f;
            m[ 0 ] = 0.70710677f * ( 1.0f - pan_level ) + l0 * pan_level;
            m[ 2 ] = 0.70710677f * ( 1.0f - pan_level ) + r0 * pan_level;
            return;
        }
        // stereo input: each input to both speakers at its 3D gains, blended with the 2D identity when PL < 1
        m[ 0 ] = 1.0f * ( 1.0f - pan_level ) + lvl[ 0 ][ 0 ] * pan_level;
        m[ 1 ] = 0.0f * ( 1.0f - pan_level ) + lvl[ 0 ][ 1 ] * pan_level;
        m[ 2 ] = 0.0f * ( 1.0f - pan_level ) + lvl[ 1 ][ 0 ] * pan_level;
        m[ 3 ] = 1.0f * ( 1.0f - pan_level ) + lvl[ 1 ][ 1 ] * pan_level;
    }

    // 2D at pan 0 (sub_100A5610): mono sqrt(1 - 0.5) = sqrt(0.5) each side; stereo straight through.
    inline void fmodex_levels_2d( int channels, float* m )
    {
        if ( channels == 1 ) { m[ 0 ] = m[ 2 ] = 0.70710677f; m[ 1 ] = m[ 3 ] = 0.0f; }
        else { m[ 0 ] = m[ 3 ] = 1.0f; m[ 1 ] = m[ 2 ] = 0.0f; }
    }
}
