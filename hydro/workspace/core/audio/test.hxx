#pragma once

// --audio-test[=Base.apf] [--audio-out=dir]: an offline check of the audio data path (ours, not retail). Parses every
// event project, decodes every bank and music stream, reports levels, and writes WAVs a person can listen to.
// No device is opened.

#include <workspace/core/audio/bank.hxx>
#include <workspace/core/audio/fev.hxx>
#include <workspace/core/audio/mixer.hxx>
#include <workspace/core/audio/events.hxx>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace audio
{
    inline void wav_write( const std::string& path, const std::vector< float >& stereo, unsigned rate )
    {
        std::FILE* f = nullptr;
        if ( fopen_s( &f, path.c_str( ), "wb" ) != 0 || !f )
            return;
        const std::uint32_t frames = static_cast< std::uint32_t >( stereo.size( ) / 2 ), data = frames * 4;
        auto u32 = [ & ]( std::uint32_t v ) { std::fwrite( &v, 4, 1, f ); };
        auto u16 = [ & ]( std::uint16_t v ) { std::fwrite( &v, 2, 1, f ); };
        std::fwrite( "RIFF", 1, 4, f ); u32( 36 + data ); std::fwrite( "WAVEfmt ", 1, 8, f );
        u32( 16 ); u16( 1 ); u16( 2 ); u32( rate ); u32( rate * 4 ); u16( 4 ); u16( 16 );
        std::fwrite( "data", 1, 4, f ); u32( data );
        for ( float s : stereo )
        {
            const int v = static_cast< int >( std::lround( std::clamp( s, -1.0f, 1.0f ) * 32767.0f ) );
            u16( static_cast< std::uint16_t >( static_cast< std::int16_t >( v ) ) );
        }
        std::fclose( f );
    }

    struct levels_t
    {
        float peak = 0.0f;
        double sum2 = 0.0;
        std::size_t n = 0, rails = 0;
        void add( float s )
        {
            const float a = std::fabs( s );
            peak = ( std::max )( peak, a );
            sum2 += static_cast< double >( s ) * s;
            ++n;
            if ( a >= 0.999f ) ++rails;
        }
        double rms_db( ) const { return n ? 10.0 * std::log10( sum2 / n + 1e-20 ) : -200.0; }
    };

    inline int audio_test( const char* pack_path, const std::string& out_dir )
    {
        c_archive pack;
        if ( !pack.open( pack_path ) )
            return 2;
        int failures = 0;
        std::size_t events = 0;
        for ( const std::string& name : pack.names( "VuAudioProjectAsset/" ) )
        {
            std::vector< std::uint8_t > bytes;
            fev_project_t p;
            const bool ok = pack.read( ( "VuAudioProjectAsset/" + name ).c_str( ), bytes ) && fev_parse( bytes, name, p );
            if ( !ok ) ++failures;
            events += p.events.size( );
            LOG_INFO( "audio-test: project %-14s %s, %3u events, %3u defs, banks %s", name.c_str( ), ok ? "ok" : "FAILED",
                      unsigned( p.events.size( ) ), unsigned( p.defs.size( ) ), p.banks.empty( ) ? "-" : p.banks[ 0 ].c_str( ) );
        }
        for ( const std::string& name : pack.names( "VuAudioBankAsset/" ) )
        {
            std::vector< std::uint8_t > bytes;
            bank_t bank;
            const bool ok = pack.read( ( "VuAudioBankAsset/" + name ).c_str( ), bytes ) && bank.load( name, bytes );
            if ( !ok ) ++failures;
            levels_t lv;
            std::size_t looped = 0;
            for ( const auto& w : bank.waves )
            {
                for ( std::int16_t s : w->pcm ) lv.add( s / 32768.0f );
                if ( w->loop_start != 0 || w->loop_end != w->frames - 1 ) ++looped;
            }
            LOG_INFO( "audio-test: bank %-14s %s, %3u waves, peak %.3f, rms %.1f dB, %u at the rails, %u with loop points",
                      name.c_str( ), ok ? "ok" : "FAILED", unsigned( bank.waves.size( ) ), lv.peak, lv.rms_db( ), unsigned( lv.rails ), unsigned( looped ) );
        }
        bool first = true;
        for ( const std::string& name : pack.names( "VuAudioStreamAsset/" ) )
        {
            std::vector< std::uint8_t > bytes;
            auto s = std::make_shared< celt_stream_t >( );
            const bool ok = pack.read( ( "VuAudioStreamAsset/" + name ).c_str( ), bytes ) && s->open( name, std::move( bytes ) );
            levels_t lv;
            std::vector< float > out;
            bool broken = false;
            if ( ok )
            {
                std::vector< float > buf( 2 * 4096 );
                for ( int done = 0; done < s->frames; done += 4096 )
                {
                    const int n = ( std::min )( 4096, s->frames - done );
                    if ( !s->read( buf.data( ), n ) ) { broken = true; break; }
                    for ( int i = 0; i < 2 * n; ++i ) lv.add( buf[ i ] );
                    if ( first && done < 44100 * 30 ) out.insert( out.end( ), buf.begin( ), buf.begin( ) + 2 * n );
                }
            }
            if ( !ok || broken ) ++failures;
            LOG_INFO( "audio-test: stream %-14s %s, %d ch, %.1f s, peak %.3f, rms %.1f dB, %u at the rails", name.c_str( ),
                      !ok ? "FAILED" : broken ? "BROKEN" : "ok", s->channels, s->frames / 44100.0, lv.peak, lv.rms_db( ), unsigned( lv.rails ) );
            if ( first && ok && !out_dir.empty( ) )
            {
                wav_write( out_dir + "/stream_" + name + ".wav", out, 44100 );
                first = false;
            }
        }
        // Events through the runtime and the mixer, offline at 48 kHz, 60 updates a second.
        {
            mixer_t mix;
            event_system_t es;
            std::uint32_t crt = 1;
            es.mixer = &mix;
            es.rand = [ &crt ]( ) { crt = crt * 214013u + 2531011u; return static_cast< int >( ( crt >> 16 ) & 0x7FFF ); };
            es.read = [ &pack ]( const std::string& a, std::vector< std::uint8_t >& out ) { return pack.read( a.c_str( ), out ); };
            int selected = -1, finished = 0, select_wave = 7;
            es.call = [ & ]( std::uint32_t, std::uint32_t, int type, const char*, int* p2, std::uintptr_t ) -> int {
                if ( type == k_cb_selectindex && p2 ) { *p2 = select_wave; selected = select_wave; }
                if ( type == k_cb_finished ) ++finished;
                return 0;
            };
            const float ear[ 3 ] = { 0, 0, 0 }, fwd[ 3 ] = { 0, 1, 0 }, up[ 3 ] = { 0, 0, 1 };
            es.listener( ear, nullptr, fwd, up );
            auto run = [ & ]( const char* path, float seconds, const float* at, const char* param, float from, float to, const std::string& wav ) {
                std::uint32_t h = 0;
                const int r = es.get_event( path, &h );
                if ( r != 0 ) { LOG_WARNING( "audio-test: getEvent '%s' = %d", path, r ); ++failures; return; }
                es.set_callback( h, 0x4B8180u, 0 );
                if ( at ) es.attributes( h, at, nullptr );
                std::uint32_t ph = 0;
                if ( param ) es.get_parameter( h, param, &ph );
                es.start( h );
                std::vector< float > out;
                levels_t lv;
                const int updates = static_cast< int >( seconds * 60.0f );
                std::vector< float > buf( 2 * 800 );
                for ( int u = 0; u < updates; ++u )
                {
                    if ( ph ) es.set_value( ph, from + ( to - from ) * u / static_cast< float >( updates ) );
                    es.update( 1000.0f / 60.0f );
                    mix.render( buf.data( ), 800, 48000 );
                    for ( float v : buf ) lv.add( v );
                    out.insert( out.end( ), buf.begin( ), buf.end( ) );
                }
                es.stop( h, true );
                LOG_INFO( "audio-test: event %-48s peak %.3f, rms %.1f dB, %u clipped, playing after %u", path, lv.peak, lv.rms_db( ), unsigned( lv.rails ), unsigned( es.playing_count( ) ) );
                if ( !out_dir.empty( ) ) wav_write( out_dir + "/" + wav + ".wav", out, 48000 );
            };
            {   // a music stream through the mixer, as vuaudio plays it (2D stereo, straight through)
                std::vector< std::uint8_t > bytes;
                auto st = std::make_shared< celt_stream_t >( );
                if ( pack.read( "VuAudioStreamAsset/Music_Hydro", bytes ) && st->open( "Music_Hydro", std::move( bytes ) ) )
                {
                    const std::uint32_t v = mix.play_stream( st, false );
                    const float m[ 4 ] = { 0.4f, 0.0f, 0.0f, 0.4f };
                    mix.set( v, m, 1.0f );
                    levels_t lv;
                    std::vector< float > buf( 2 * 800 ), out;
                    for ( int u = 0; u < 60 * 5; ++u )
                    {
                        mix.render( buf.data( ), 800, 48000 );
                        for ( float x : buf ) lv.add( x );
                        out.insert( out.end( ), buf.begin( ), buf.end( ) );
                    }
                    mix.stop( v );
                    LOG_INFO( "audio-test: music through the mixer: peak %.3f, rms %.1f dB, %u clipped", lv.peak, lv.rms_db( ), unsigned( lv.rails ) );
                    if ( !out_dir.empty( ) ) wav_write( out_dir + "/music_mixed.wav", out, 48000 );
                }
            }
            run( "Global/Voice/copilot", 4.0f, nullptr, nullptr, 0, 0, "copilot_7" );
            LOG_INFO( "audio-test: copilot SELECTINDEX answered %d, EVENTFINISHED %d", selected, finished );
            const float near_[ 3 ] = { 10.0f, 10.0f, 0.0f };
            run( "Hydroelectric/pump_room/pistons", 4.0f, near_, nullptr, 0, 0, "pistons_14m" );
            run( "Global/Engines/Engines_Player/Banshee/run", 6.0f, nullptr, "rpm", 0.0f, 1.0f, "banshee_rpm_sweep" );
        }
        LOG_INFO( "audio-test: %u events in all, %d failures", unsigned( events ), failures );
        return failures ? 1 : 0;
    }
}
