#pragma once

// The software mix that stands where FMOD Ex's mixer stood (fmodexMetro.dll): platform independent, pulled in stereo
// float frames by the device (impl/audio.c). The FMOD event runtime above it decides which waves play, their gains and
// their pitch; this file only plays them.
//
// Resampling is linear interpolation, FMOD Ex's default (FMOD_DSP_RESAMPLER_LINEAR in FMOD_ADVANCEDSETTINGS).
// SUBSTITUTION (flagged): gain changes ramp linearly across one device block instead of FMOD Ex's own volume ramp
// (not reversed); it only removes the zipper click of a step change. Output is clamped to [-1, 1], as FMOD's float
// mix is when converted to the device format.

#include <workspace/core/audio/bank.hxx>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

extern "C"
{
    typedef void ( *hydro_audio_pull )( void* user, float* stereo, unsigned frames );
    unsigned hydro_audio_open( hydro_audio_pull pull, void* user );
    void hydro_audio_close( void );
}

namespace audio
{
    struct voice_t
    {
        std::uint32_t id = 0;
        std::shared_ptr< const wave_t > wave;
        std::shared_ptr< celt_stream_t > stream;
        double pos = 0.0;            // frames into the wave
        float pitch = 1.0f;          // frequency ratio (1 = the wave's own rate)
        float left = 0.0f, right = 0.0f;
        float cur_left = 0.0f, cur_right = 0.0f;
        bool loop = false;
        bool paused = false;
        bool ended = false;          // a oneshot ran out (the owner reads it, then stops the voice)
        bool fresh = true;           // starts at its gains without a ramp
        float hist[ 2 ] = { }, hist_next[ 2 ] = { };   // a stream's interpolation window
    };

    struct mixer_t
    {
        ~mixer_t( ) { close( ); }

        // Opens the system's default output device. Answers its rate, 0 when none opened (the mix then never runs).
        unsigned open( )
        {
            m_rate = hydro_audio_open( []( void* u, float* out, unsigned n ) { static_cast< mixer_t* >( u )->render( out, n ); }, this );
            if ( m_rate == 0 )
                LOG_WARNING( "audio: no output device opened - silent" );
            else
                LOG_INFO( "audio: output device open at %u Hz", m_rate );
            return m_rate;
        }

        void close( )
        {
            hydro_audio_close( );
            m_rate = 0;
        }

        unsigned rate( ) const { return m_rate; }

        std::uint32_t play( std::shared_ptr< const wave_t > wave, bool loop, bool paused )
        {
            std::lock_guard< std::mutex > lock( m_mutex );
            voice_t v;
            v.id = next_id( );
            v.wave = std::move( wave );
            v.loop = loop;
            v.paused = paused;
            m_voices.push_back( std::move( v ) );
            return m_voices.back( ).id;
        }

        std::uint32_t play_stream( std::shared_ptr< celt_stream_t > stream, bool paused )
        {
            std::lock_guard< std::mutex > lock( m_mutex );
            voice_t v;
            v.id = next_id( );
            v.stream = std::move( stream );
            v.loop = true;
            v.paused = paused;
            m_voices.push_back( std::move( v ) );
            return m_voices.back( ).id;
        }

        void set( std::uint32_t id, float left, float right, float pitch )
        {
            std::lock_guard< std::mutex > lock( m_mutex );
            if ( voice_t* v = find( id ) )
            {
                v->left = left;
                v->right = right;
                v->pitch = pitch;
            }
        }

        void pause( std::uint32_t id, bool paused )
        {
            std::lock_guard< std::mutex > lock( m_mutex );
            if ( voice_t* v = find( id ) )
                v->paused = paused;
        }

        void stop( std::uint32_t id )
        {
            std::lock_guard< std::mutex > lock( m_mutex );
            m_voices.erase( std::remove_if( m_voices.begin( ), m_voices.end( ), [ id ]( const voice_t& v ) { return v.id == id; } ), m_voices.end( ) );
        }

        // False once the voice is gone or a oneshot reached its end.
        bool playing( std::uint32_t id )
        {
            std::lock_guard< std::mutex > lock( m_mutex );
            const voice_t* v = find( id );
            return v && !v->ended;
        }

        // Frames played so far (for the owner's timing); -1 when gone.
        double position( std::uint32_t id )
        {
            std::lock_guard< std::mutex > lock( m_mutex );
            const voice_t* v = find( id );
            return v ? v->pos : -1.0;
        }

        // The device's pull. Also callable directly (offline renders, tests) with any `rate`.
        void render( float* out, unsigned frames, unsigned rate_override = 0 )
        {
            const unsigned rate = rate_override ? rate_override : ( m_rate ? m_rate : 48000u );
            std::fill( out, out + 2 * frames, 0.0f );
            std::lock_guard< std::mutex > lock( m_mutex );
            m_scratch.resize( 2 * static_cast< std::size_t >( frames ) );
            for ( voice_t& v : m_voices )
            {
                if ( v.paused || v.ended )
                    continue;
                if ( v.fresh )
                {
                    v.cur_left = v.left;
                    v.cur_right = v.right;
                    v.fresh = false;
                }
                const float dl = ( v.left - v.cur_left ) / static_cast< float >( frames );
                const float dr = ( v.right - v.cur_right ) / static_cast< float >( frames );
                if ( v.stream )
                    mix_stream( v, out, frames, rate, dl, dr );
                else if ( v.wave && v.wave->frames > 0 )
                    mix_wave( v, out, frames, rate, dl, dr );
                v.cur_left = v.left;
                v.cur_right = v.right;
            }
            for ( unsigned i = 0; i < 2 * frames; ++i )
                out[ i ] = std::clamp( out[ i ], -1.0f, 1.0f );
        }

    private:
        void mix_wave( voice_t& v, float* out, unsigned frames, unsigned rate, float dl, float dr )
        {
            const wave_t& w = *v.wave;
            const double step = static_cast< double >( w.rate ) * v.pitch / rate;
            const int ch = w.channels;
            const int loop_start = std::clamp( w.loop_start, 0, w.frames - 1 );
            const int loop_end = std::clamp( w.loop_end, loop_start, w.frames - 1 );
            float gl = v.cur_left, gr = v.cur_right;
            for ( unsigned i = 0; i < frames; ++i, gl += dl, gr += dr )
            {
                const int i0 = static_cast< int >( v.pos );
                if ( !v.loop && i0 >= w.frames )
                {
                    v.ended = true;
                    return;
                }
                int i1 = i0 + 1;
                if ( v.loop && i1 > loop_end )
                    i1 = loop_start;
                if ( i1 >= w.frames )
                    i1 = w.frames - 1;
                const float t = static_cast< float >( v.pos - i0 );
                const std::int16_t* a = w.pcm.data( ) + static_cast< std::size_t >( i0 ) * ch;
                const std::int16_t* b = w.pcm.data( ) + static_cast< std::size_t >( i1 ) * ch;
                const float l = ( a[ 0 ] + ( b[ 0 ] - a[ 0 ] ) * t ) * ( 1.0f / 32768.0f );
                const float r = ch > 1 ? ( a[ 1 ] + ( b[ 1 ] - a[ 1 ] ) * t ) * ( 1.0f / 32768.0f ) : l;
                out[ 2 * i ] += l * gl;
                out[ 2 * i + 1 ] += r * gr;
                v.pos += step;
                if ( v.loop && v.pos >= loop_end + 1 )
                    v.pos = loop_start + std::fmod( v.pos - ( loop_end + 1 ), static_cast< double >( loop_end + 1 - loop_start ) );
            }
        }

        // A CELT stream at 44100 Hz: decoded on demand into a 2-frame history window, resampled to the device.
        void mix_stream( voice_t& v, float* out, unsigned frames, unsigned rate, float dl, float dr )
        {
            celt_stream_t& s = *v.stream;
            const double step = 44100.0 * v.pitch / rate;
            float gl = v.cur_left, gr = v.cur_right;
            for ( unsigned i = 0; i < frames; ++i, gl += dl, gr += dr )
            {
                while ( v.pos >= 1.0 )
                {
                    v.hist[ 0 ] = v.hist_next[ 0 ];
                    v.hist[ 1 ] = v.hist_next[ 1 ];
                    if ( !s.read( v.hist_next, 1 ) )
                    {
                        v.ended = true;
                        return;
                    }
                    v.pos -= 1.0;
                }
                const float t = static_cast< float >( v.pos );
                out[ 2 * i ] += ( v.hist[ 0 ] + ( v.hist_next[ 0 ] - v.hist[ 0 ] ) * t ) * gl;
                out[ 2 * i + 1 ] += ( v.hist[ 1 ] + ( v.hist_next[ 1 ] - v.hist[ 1 ] ) * t ) * gr;
                v.pos += step;
            }
        }

        std::uint32_t next_id( )
        {
            if ( ++m_next == 0 )
                m_next = 1;
            return m_next;
        }

        voice_t* find( std::uint32_t id )
        {
            for ( voice_t& v : m_voices )
                if ( v.id == id )
                    return &v;
            return nullptr;
        }

        unsigned m_rate = 0;
        std::uint32_t m_next = 0;
        std::mutex m_mutex;
        std::vector< voice_t > m_voices;
        std::vector< float > m_scratch;
    };
}
