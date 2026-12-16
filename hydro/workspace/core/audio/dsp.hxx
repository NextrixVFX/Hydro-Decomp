#pragma once

// FMOD Ex 4.41's built-in effects the game's events use (fmodexMetro.dll; hydro-tools/audio/SPEC-dsp.md, addresses
// there): Distortion (type 8), Highpass (5), Lowpass (3), Lowpass Simple (18), IT Lowpass (4). Each runs on a voice's
// stereo signal after its levels (FMOD folds group / distance volume into the channel, so the effect sees the final
// level - which is what makes Distortion loud).
// SUBSTITUTIONS (flagged): an effect sits on its layer's ChannelGroup in FMOD, mixing every channel of the layer
// first; here each voice carries its own copy (identical while a layer plays one channel, which is every looping
// layer in the data). The denormal offset (±1e-20, sign flipped per frame) is per instance, not FMOD's per-type static.

#include <cmath>
#include <cstdint>

namespace audio
{
    enum dsp_type_t : int { k_dsp_none = 0, k_dsp_lowpass = 3, k_dsp_itlowpass = 4, k_dsp_highpass = 5, k_dsp_distortion = 8, k_dsp_lowpass_simple = 18 };

    // The parameter-desc ranges (getParameterInfo answers these; setParameter clamps to them).
    inline void dsp_range( int type, int index, float& mn, float& mx )
    {
        mn = 0.0f; mx = 1.0f;
        if ( type == k_dsp_distortion ) { mn = 0.0f; mx = 1.0f; }
        else if ( type == k_dsp_highpass || type == k_dsp_lowpass ) { if ( index == 0 ) { mn = 10.0f; mx = 22000.0f; } else { mn = 1.0f; mx = 10.0f; } }
        else if ( type == k_dsp_lowpass_simple ) { mn = 10.0f; mx = 22000.0f; }
        else if ( type == k_dsp_itlowpass ) { if ( index == 0 ) { mn = 1.0f; mx = 22000.0f; } else { mn = 1.0f; mx = 127.0f; } }
    }

    inline float dsp_default( int type, int index )
    {
        if ( type == k_dsp_distortion ) return 0.5f;
        if ( index == 0 ) return 5000.0f;
        return 1.0f;
    }

    inline int dsp_type_of( const char* name )
    {
        if ( !name ) return k_dsp_none;
        const auto is = [ name ]( const char* n ) { const char* a = name; while ( *a && *a == *n ) { ++a; ++n; } return *a == 0 && *n == 0; };
        if ( is( "FMOD Distortion" ) ) return k_dsp_distortion;
        if ( is( "FMOD Highpass" ) ) return k_dsp_highpass;
        if ( is( "FMOD Lowpass" ) ) return k_dsp_lowpass;
        if ( is( "FMOD Lowpass Simple" ) ) return k_dsp_lowpass_simple;
        if ( is( "FMOD IT Lowpass" ) ) return k_dsp_itlowpass;
        return k_dsp_none;
    }

    struct dsp_t
    {
        int type = k_dsp_none;
        float target[ 2 ] = { };            // the parameters as set (clamped)
        bool made = false;
        float fs = 48000.0f;
        float dn = 1e-20f;
        // highpass / lowpass glide
        float cut = 0.0f, res = 0.0f, cut_max = 0.0f;
        // highpass biquad
        float a0 = 1.0f, a1 = 0.0f, a2 = 0.0f, b0 = 1.0f, b1 = 0.0f, b2 = 0.0f;
        float x1[ 2 ] = { }, x2[ 2 ] = { }, y1[ 2 ] = { }, y2[ 2 ] = { };
        // lowpass (4-pole): f[148..156], the stage gains, 4 states per channel
        float f[ 9 ] = { };
        float gain[ 2 ] = { 1.0f, 1.0f };
        float st[ 2 ][ 4 ] = { };
        // lowpass simple
        float a = 1.0f;
        float s1[ 2 ] = { }, s2[ 2 ] = { };
        // IT lowpass
        float A = 0.0f, B = 0.0f, C = 0.0f;

        void set( int index, float v )   // setParameter: clamp to the desc range
        {
            float mn, mx;
            dsp_range( type, index, mn, mx );
            v = v < mn ? mn : v > mx ? mx : v;
            if ( ( type == k_dsp_highpass || type == k_dsp_lowpass ) && index == 0 && made && v >= cut_max ) v = cut_max;
            target[ index & 1 ] = v;
        }

        void create( int t, float rate )
        {
            type = t;
            fs = rate;
            target[ 0 ] = dsp_default( t, 0 );
            target[ 1 ] = dsp_default( t, 1 );
            cut_max = fs * 0.5f - 10.0f;
            if ( type == k_dsp_highpass ) { res = target[ 1 ]; cut = target[ 0 ]; hp_coeffs( ); }
            else if ( type == k_dsp_lowpass ) { res = target[ 1 ]; cut = target[ 0 ]; lp_coeffs( ); }
            else if ( type == k_dsp_lowpass_simple ) { cut = target[ 0 ]; lps_coeff( ); }
            else if ( type == k_dsp_itlowpass ) { res = target[ 1 ]; cut = target[ 0 ]; it_coeffs( ); }
            made = true;
        }

        // ---- Highpass (10062FE0 / 10064100 / 100631C0) ----
        void hp_coeffs( )
        {
            const float w = ( cut * 6.2831855f ) / fs;
            const float cs = std::cos( w ), sn = std::sin( w );
            b0 = ( cs + 1.0f ) * 0.5f; b1 = -( cs + 1.0f ); b2 = b0;
            const float alpha = sn / ( res * 2.0f );
            a0 = alpha + 1.0f; a1 = cs * -2.0f; a2 = 1.0f - alpha;
        }
        float hp_sample( int c, float in )
        {
            const float x = in + dn;
            const float y = ( ( ( ( b0 * x + b1 * x1[ c ] ) + b2 * x2[ c ] ) - a1 * y1[ c ] ) - a2 * y2[ c ] ) * ( 1.0f / a0 );
            x2[ c ] = x1[ c ]; x1[ c ] = x; y2[ c ] = y1[ c ]; y1[ c ] = y;
            return y;
        }

        // ---- Lowpass (sub_10067650 coeffs, 10065E40 filter) ----
        void lp_coeffs( )
        {
            static const float proto[ 2 ][ 6 ] = { { 1.0f, 0.0f, 0.0f, 1.0f, 0.76536697f, 1.0f }, { 1.0f, 0.0f, 0.0f, 1.0f, 1.847759f, 1.0f } };
            const float Q = res;
            float fc = cut;
            if ( Q < 1.0f ) return;
            if ( fc > fs * 0.5f ) fc = fs * 0.5f - 10.0f;
            const float pi = static_cast< float >( std::atan( 1.0 ) ) * 4.0f;
            const float k = std::tan( ( pi * fc ) / fs );
            const float wp = k * ( fs * 2.0f );
            const float invQ = 1.0f / Q, invWp = 1.0f / wp, invWp2 = 1.0f / ( wp * wp );
            float gprod = 1.0f;
            for ( int s = 0; s < 2; ++s )
            {
                const float* P = proto[ s ];
                const float A1x2 = ( P[ 1 ] / wp ) * 2.0f;
                const float A2 = P[ 2 ] / ( wp * wp );
                const float A2f4 = ( A2 * 4.0f ) * fs;
                const float B2 = P[ 5 ] * invWp2;
                const float B1x2 = ( ( P[ 4 ] * invQ ) * invWp ) * 2.0f;
                const float B2f4 = ( B2 * 4.0f ) * fs;
                const float ad = ( ( A1x2 + A2f4 ) * fs ) + P[ 0 ];
                const float bd = ( ( B1x2 + B2f4 ) * fs ) + P[ 3 ];
                const float ibd = 1.0f / bd;
                const float B2c = ( ( B2f4 * fs ) - ( B1x2 * fs ) + P[ 3 ] ) * ibd;
                const float g = ( ibd * ad ) * 1.0f;
                const float B1c = ( P[ 3 ] * 2.0f - ( ( B2 * 8.0f ) * fs ) * fs ) * ibd;
                const float iad = 1.0f / ad;
                const float A1c = ( P[ 0 ] * 2.0f - ( ( A2 * 8.0f ) * fs ) * fs ) * iad;
                const float A2c = ( ( ( A2f4 * fs ) - ( A1x2 * fs ) ) + P[ 0 ] ) * iad;
                if ( gain[ s ] != 0.0f )
                    for ( int c = 0; c < 2; ++c ) st[ c ][ s ] = ( g / gain[ s ] ) * st[ c ][ s ];
                gain[ s ] = g;
                gprod = g * gprod;
                f[ 1 + 4 * s ] = B1c; f[ 2 + 4 * s ] = B2c; f[ 3 + 4 * s ] = A1c; f[ 4 + 4 * s ] = A2c;
            }
            f[ 0 ] = gprod;
        }
        float lp_sample( int c, float in )
        {
            float* s = st[ c ];
            const float x = in + dn;
            const float w = ( ( x * f[ 0 ] ) - s[ 0 ] * f[ 1 ] ) - s[ 1 ] * f[ 2 ];
            const float v = ( ( f[ 3 ] * s[ 0 ] + f[ 4 ] * s[ 1 ] ) - s[ 2 ] * f[ 5 ] ) - s[ 3 ] * f[ 6 ];
            const float y2 = v + w;
            const float out = y2 + ( f[ 8 ] * s[ 3 ] + f[ 7 ] * s[ 2 ] );
            s[ 1 ] = s[ 0 ]; s[ 0 ] = w; s[ 3 ] = s[ 2 ]; s[ 2 ] = y2;
            return out;
        }

        // ---- Lowpass Simple (10068BE0 / 10068D00) ----
        void lps_coeff( )
        {
            const float invfs = 1.0f / fs, th = fs * 0.31830987f;
            if ( cut < 22000.0f )
                a = th < cut ? ( cut - th ) / ( ( 22000.0f - th ) * 3.0f ) + 0.66666669f : invfs / ( ( 1.0f / ( cut * 6.2831855f ) ) + invfs );
            else
                a = 1.0f;
        }

        // ---- IT Lowpass (sub_10067D50 / 10067E90) ----
        void it_coeffs( )
        {
            const float fc = ( 6.2831855f / fs ) * cut;
            const float dmp = static_cast< float >( std::pow( 10.0, static_cast< double >( ( res * 0.1875f ) * -0.05f ) ) );
            const float d = dmp * 2.0f;
            float t = ( 1.0f - d ) * fc;
            if ( t > 2.0f ) t = 2.0f;
            const float dd = ( d - t ) * ( 1.0f / fc );
            const float e = static_cast< float >( std::pow( static_cast< double >( 1.0f / fc ), 2.0 ) );
            A = 1.0f / ( ( dd + 1.0f ) + e );
            B = ( ( e + dd ) + e ) * A;
            C = -( A * e );
            if ( A < 0.0000099999997f ) A = 0.0f;
            if ( B > 1.999f && C < -0.99900001f ) { B = 2.0f; C = -1.0f; }
        }

        // One stereo block, in place.
        void process( float* buf, unsigned frames )
        {
            switch ( type )
            {
            case k_dsp_distortion:
            {
                const float level = target[ 0 ];
                const float k = level >= 1.0f ? 19994.682f : ( level * 2.0f ) / ( 1.0f - level );
                const float kp1 = k + 1.0f;
                for ( unsigned i = 0; i < 2 * frames; ++i ) buf[ i ] = ( buf[ i ] * kp1 ) / ( std::fabs( buf[ i ] ) * k + 1.0f );
                return;
            }
            case k_dsp_highpass:
            case k_dsp_lowpass:
            {
                unsigned i = 0;
                // the glide: one frame at a time until settled (resonance 1.0 a frame, cutoff 1% + 10 Hz)
                for ( ; i < frames && ( res != target[ 1 ] || cut != target[ 0 ] ); ++i )
                {
                    const float step = cut * 0.0099999998f + 10.0f;
                    if ( target[ 1 ] > res ) { res += 1.0f; if ( !( res < target[ 1 ] ) ) res = target[ 1 ]; }
                    else if ( res > target[ 1 ] ) { res -= 1.0f; if ( !( target[ 1 ] < res ) ) res = target[ 1 ]; }
                    if ( target[ 0 ] > cut ) { cut += step; if ( !( cut < target[ 0 ] ) ) cut = target[ 0 ]; }
                    else if ( cut > target[ 0 ] ) { cut -= step; if ( !( target[ 0 ] < cut ) ) cut = target[ 0 ]; }
                    if ( type == k_dsp_highpass ) hp_coeffs( ); else lp_coeffs( );
                    for ( int c = 0; c < 2; ++c ) buf[ 2 * i + c ] = type == k_dsp_highpass ? hp_sample( c, buf[ 2 * i + c ] ) : lp_sample( c, buf[ 2 * i + c ] );
                    dn = -dn;
                }
                if ( type == k_dsp_highpass && cut < 2.0f ) return;
                for ( ; i < frames; ++i )
                {
                    for ( int c = 0; c < 2; ++c ) buf[ 2 * i + c ] = type == k_dsp_highpass ? hp_sample( c, buf[ 2 * i + c ] ) : lp_sample( c, buf[ 2 * i + c ] );
                    dn = -dn;
                }
                return;
            }
            case k_dsp_lowpass_simple:
            {
                if ( cut != target[ 0 ] ) { cut = target[ 0 ]; lps_coeff( ); }
                if ( a == 1.0f ) return;   // the exact passthrough at 22000
                for ( unsigned i = 0; i < frames; ++i )
                {
                    for ( int c = 0; c < 2; ++c )
                    {
                        const float x = buf[ 2 * i + c ] + dn;
                        s1[ c ] = s1[ c ] + ( x - s1[ c ] ) * a;
                        s2[ c ] = s2[ c ] + ( s1[ c ] - s2[ c ] ) * a;
                        buf[ 2 * i + c ] = s2[ c ];
                    }
                    dn = -dn;
                }
                return;
            }
            case k_dsp_itlowpass:
            {
                if ( res != target[ 1 ] || cut != target[ 0 ] ) { res = target[ 1 ]; cut = target[ 0 ]; it_coeffs( ); }
                for ( unsigned i = 0; i < frames; ++i )
                {
                    for ( int c = 0; c < 2; ++c )
                    {
                        const float x = buf[ 2 * i + c ] + dn;
                        const float y = ( ( x * A ) + ( B * y1[ c ] ) ) + ( C * y2[ c ] );
                        y2[ c ] = y1[ c ]; y1[ c ] = y;
                        buf[ 2 * i + c ] = y;
                    }
                    dn = -dn;
                }
                return;
            }
            default:
                return;
            }
        }
    };
}
