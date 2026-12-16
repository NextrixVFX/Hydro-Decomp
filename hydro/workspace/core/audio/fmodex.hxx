#pragma once

// The low-level FMOD Ex rules the event runtime hands down to fmodexMetro.dll: 3D distance attenuation and panning,
// and 2D levels. PENDING: these bodies are placeholders until fmodexMetro.dll's own code is read
// (hydro-tools/audio/fmod/fmodexMetro.dll.c); each is flagged where it is not yet from the binary.

#include <cmath>

namespace audio
{
    struct fmodex_listener_t
    {
        float pos[ 3 ] = { }, vel[ 3 ] = { };
        float forward[ 3 ] = { 0.0f, 0.0f, 1.0f }, up[ 3 ] = { 0.0f, 1.0f, 0.0f };
    };

    // PENDING (not from the binary yet): FMOD Ex's documented rolloff models - log min/d, linear (max-d)/(max-min),
    // custom with no curve = 1 - and a constant-power pan from the listener's right axis.
    inline void fmodex_3d( const fmodex_listener_t& l, unsigned mode, float min_d, float max_d, float pan_level, const float* p, float& gl, float& gr )
    {
        const float d[ 3 ] = { p[ 0 ] - l.pos[ 0 ], p[ 1 ] - l.pos[ 1 ], p[ 2 ] - l.pos[ 2 ] };
        const float dist = std::sqrt( d[ 0 ] * d[ 0 ] + d[ 1 ] * d[ 1 ] + d[ 2 ] * d[ 2 ] );
        float att = 1.0f;
        if ( mode & 0x4000000u )
            att = 1.0f;
        else if ( mode & 0x200000u )
            att = dist <= min_d ? 1.0f : dist >= max_d ? 0.0f : ( max_d - dist ) / ( max_d - min_d );
        else
        {
            const float dd = dist > max_d ? max_d : dist;
            att = dd <= min_d || dd <= 0.0f ? 1.0f : min_d / dd;
        }
        // right = up x forward (left-handed)
        const float* f = l.forward;
        const float* u = l.up;
        const float r[ 3 ] = { u[ 1 ] * f[ 2 ] - u[ 2 ] * f[ 1 ], u[ 2 ] * f[ 0 ] - u[ 0 ] * f[ 2 ], u[ 0 ] * f[ 1 ] - u[ 1 ] * f[ 0 ] };
        float pan = 0.0f;
        if ( dist > 1e-6f )
            pan = ( d[ 0 ] * r[ 0 ] + d[ 1 ] * r[ 1 ] + d[ 2 ] * r[ 2 ] ) / dist * pan_level;
        const float a = ( pan + 1.0f ) * 0.78539816f;
        gl = att * std::cos( a ) * 1.41421356f;
        gr = att * std::sin( a ) * 1.41421356f;
        if ( gl > att ) gl = att;
        if ( gr > att ) gr = att;
    }

    // PENDING: a 2D sound at default pan plays at full level on both sides.
    inline void fmodex_2d( float& gl, float& gr )
    {
        ( void )gl;
        ( void )gr;
    }
}
