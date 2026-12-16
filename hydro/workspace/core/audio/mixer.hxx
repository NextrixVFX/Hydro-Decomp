#pragma once

// The software mix that stands where FMOD Ex's mixer stood (fmodexMetro.dll): platform independent, pulled in stereo
// float frames by the device (impl/audio.c). The FMOD event runtime above it decides which waves play, their gains and
// their pitch; this file only plays them.
//
// Resampling is linear interpolation, FMOD Ex's default (FMOD_DSP_RESAMPLER_LINEAR in FMOD_ADVANCEDSETTINGS).
// Levels are FMOD Ex's 2 x 2 speaker matrix (fmodex.hxx); every change ramps linearly over 64 output samples
// (sub_1005CFB0: delta = (target - current) / 64), a new voice from 0. Output is clamped to [-1, 1], as FMOD's float
// mix is when converted to the device format.

#include <workspace/core/audio/bank.hxx>
#include <workspace/core/audio/dsp.hxx>
#include <workspace/core/audio/reverb.hxx>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <map>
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
        float target[ 4 ] = { };     // L <- in0, L <- in1, R <- in0, R <- in1
        float level[ 4 ] = { };      // the ramped levels the mix uses
        float delta[ 4 ] = { };
        int ramp = 0;                // samples of ramp left
        bool loop = false;
        bool paused = false;
        bool ended = false;          // a oneshot ran out (the owner reads it, then stops the voice)
        float hist[ 2 ] = { }, hist_next[ 2 ] = { };   // a stream's interpolation window
        std::vector< dsp_t > fx;     // its layer's effects, in order (dsp.hxx)
        float send = 0.0f;           // the reverb send relative to its levels (reverb.hxx; 0 = none)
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

        // The speaker matrix (fmodex.hxx) and the frequency ratio. A level change starts a 64-sample ramp.
        void set( std::uint32_t id, const float* m, float pitch )
        {
            std::lock_guard< std::mutex > lock( m_mutex );
            if ( voice_t* v = find( id ) )
            {
                float moved = 0.0f;
                for ( int k = 0; k < 4; ++k )
                {
                    v->target[ k ] = m[ k ];
                    v->delta[ k ] = ( m[ k ] - v->level[ k ] ) * 0.015625f;
                    moved += std::fabs( v->delta[ k ] );
                }
                if ( moved >= 1e-6f )
                    v->ramp = 64;
                v->pitch = pitch;
            }
        }

        // The layer's effects: `types[ k ]` with parameters `p0 / p1` (NaN = untouched); a bypassed one is skipped.
        struct fx_desc_t { int type = 0; float p[ 2 ] = { NAN, NAN }; bool bypass = false; };
        void set_fx( std::uint32_t id, const fx_desc_t* d, int n )
        {
            std::lock_guard< std::mutex > lock( m_mutex );
            voice_t* v = find( id );
            if ( !v ) return;
            if ( static_cast< int >( v->fx.size( ) ) != n )
            {
                v->fx.assign( static_cast< std::size_t >( n ), dsp_t{ } );
                for ( int k = 0; k < n; ++k ) v->fx[ k ].create( d[ k ].type, static_cast< float >( m_rate ? m_rate : 48000u ) );
            }
            for ( int k = 0; k < n; ++k )
            {
                dsp_t& x = v->fx[ k ];
                if ( x.type != d[ k ].type ) x.create( d[ k ].type, static_cast< float >( m_rate ? m_rate : 48000u ) );
                for ( int i = 0; i < 2; ++i ) if ( !std::isnan( d[ k ].p[ i ] ) ) x.set( i, d[ k ].p[ i ] );
                m_bypass[ id ].resize( static_cast< std::size_t >( n ) );
                m_bypass[ id ][ k ] = d[ k ].bypass;
            }
        }

        // The voice's reverb send as a ratio of its dry levels (events.hxx computes FMOD's send / dry).
        void set_send( std::uint32_t id, float ratio )
        {
            std::lock_guard< std::mutex > lock( m_mutex );
            if ( voice_t* v = find( id ) ) v->send = ratio;
        }

        // The 3D/ambient reverb's morphed properties (null = OFF: the DSP stays but receives nothing to keep).
        void set_reverb( const reverb_props_t& p )
        {
            std::lock_guard< std::mutex > lock( m_mutex );
            m_reverb_target = p;
            m_reverb_dirty = true;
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
            m_bypass.erase( id );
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
            m_wet.assign( 2 * static_cast< std::size_t >( frames ), 0.0f );
            bool any_wet = false;
            for ( voice_t& v : m_voices )
            {
                if ( v.paused || v.ended )
                    continue;
                float* dst = out;
                if ( !v.fx.empty( ) || v.send > 0.0f )
                {
                    std::fill( m_scratch.begin( ), m_scratch.end( ), 0.0f );
                    dst = m_scratch.data( );
                }
                if ( v.stream )
                    mix_stream( v, dst, frames, rate );
                else if ( v.wave && v.wave->frames > 0 )
                    mix_wave( v, dst, frames, rate );
                if ( !v.fx.empty( ) || v.send > 0.0f )
                {
                    const auto by = m_bypass.find( v.id );
                    for ( std::size_t k = 0; k < v.fx.size( ); ++k )
                        if ( by == m_bypass.end( ) || k >= by->second.size( ) || !by->second[ k ] )
                            v.fx[ k ].process( m_scratch.data( ), frames );
                    for ( unsigned i = 0; i < 2 * frames; ++i ) out[ i ] += m_scratch[ i ];
                    if ( v.send > 0.0f )
                    {
                        any_wet = true;
                        for ( unsigned i = 0; i < 2 * frames; ++i ) m_wet[ i ] += m_scratch[ i ] * v.send;
                    }
                }
            }
            // The 3D reverb DSP (sys+0x61A0's SFX reverb): its input channels summed to mono, its wet into the output.
            if ( m_reverb_dirty )
            {
                if ( !m_reverb.made ) m_reverb.create( static_cast< float >( rate ) );
                m_reverb.apply( m_reverb_target );
                m_reverb_dirty = false;
            }
            if ( m_reverb.made )
            {
                m_mono.resize( frames );
                for ( unsigned i = 0; i < frames; ++i ) m_mono[ i ] = any_wet ? m_wet[ 2 * i ] + m_wet[ 2 * i + 1 ] : 0.0f;
                m_reverb.process( m_mono.data( ), out, frames );
            }
            for ( unsigned i = 0; i < 2 * frames; ++i )
                out[ i ] = std::clamp( out[ i ], -1.0f, 1.0f );
        }

    private:
        void mix_wave( voice_t& v, float* out, unsigned frames, unsigned rate )
        {
            const wave_t& w = *v.wave;
            const double step = static_cast< double >( w.rate ) * v.pitch / rate;
            const int ch = w.channels;
            const int loop_start = std::clamp( w.loop_start, 0, w.frames - 1 );
            const int loop_end = std::clamp( w.loop_end, loop_start, w.frames - 1 );
            for ( unsigned i = 0; i < frames; ++i )
            {
                step_ramp( v );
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
                const float r = ch > 1 ? ( a[ 1 ] + ( b[ 1 ] - a[ 1 ] ) * t ) * ( 1.0f / 32768.0f ) : 0.0f;
                out[ 2 * i ] += l * v.level[ 0 ] + r * v.level[ 1 ];
                out[ 2 * i + 1 ] += l * v.level[ 2 ] + r * v.level[ 3 ];
                v.pos += step;
                if ( v.loop && v.pos >= loop_end + 1 )
                    v.pos = loop_start + std::fmod( v.pos - ( loop_end + 1 ), static_cast< double >( loop_end + 1 - loop_start ) );
            }
        }

        // A CELT stream at 44100 Hz: decoded on demand into a 2-frame history window, resampled to the device.
        void mix_stream( voice_t& v, float* out, unsigned frames, unsigned rate )
        {
            celt_stream_t& s = *v.stream;
            const double step = 44100.0 * v.pitch / rate;
            for ( unsigned i = 0; i < frames; ++i )
            {
                step_ramp( v );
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
                const float l = v.hist[ 0 ] + ( v.hist_next[ 0 ] - v.hist[ 0 ] ) * t, r = v.hist[ 1 ] + ( v.hist_next[ 1 ] - v.hist[ 1 ] ) * t;
                out[ 2 * i ] += l * v.level[ 0 ] + r * v.level[ 1 ];
                out[ 2 * i + 1 ] += l * v.level[ 2 ] + r * v.level[ 3 ];
                v.pos += step;
            }
        }

        static void step_ramp( voice_t& v )
        {
            if ( v.ramp <= 0 ) return;
            for ( int k = 0; k < 4; ++k ) v.level[ k ] += v.delta[ k ];
            if ( --v.ramp == 0 )
                for ( int k = 0; k < 4; ++k ) v.level[ k ] = v.target[ k ];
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
        std::map< std::uint32_t, std::vector< bool > > m_bypass;
        std::vector< float > m_wet, m_mono;
        sfx_reverb_t m_reverb;
        reverb_props_t m_reverb_target;
        bool m_reverb_dirty = false;
    };
}
