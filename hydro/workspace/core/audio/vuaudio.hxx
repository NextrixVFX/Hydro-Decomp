#pragma once

// VuAudio (g_vuaudio 0x759010: +8 the FMOD EventSystem, +0xC the FMOD System) and the game-side audio pieces that
// sit directly on FMOD: the category ducking 0x4F94B0 / 0x4F95B0 / 0x4F97C0, the update 0x4F9780, the music stream
// object 0x564510 / 0x564760 and g_vugameutil's music cue 0x4D2DE0. FMOD itself is audio/events.hxx + mixer.hxx.

#include <workspace/core/audio/events.hxx>
#include <workspace/core/audio/mixer.hxx>

#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace audio
{
    struct vuaudio_t
    {
        mixer_t mixer;
        event_system_t events;

        // ---- ducking (VuAudio +0x30 a map category -> entries; +0x38 the next id) ----
        struct duck_t
        {
            std::uint32_t id = 0;
            float elapsed = 0.0f;    // +4
            float duration = 0.0f;   // +8
            float db = 0.0f;         // +12
        };
        struct duck_list_t
        {
            std::string category;
            std::vector< duck_t > entries;
        };
        std::vector< duck_list_t > ducks;
        std::uint32_t next_duck = 0;

        // 0x4F94B0 (volume dB, time, category): nothing (0) unless volume < 0 and the category exists; else the next id,
        // and an entry { id, 0, time, volume } appended to that category's list.
        std::uint32_t duck( const std::string& category, float db, float time )
        {
            if ( !( db < 0.0f ) || !events.has_category( category.c_str( ) ) )
                return 0;
            const std::uint32_t id = next_duck++;
            duck_list_t* list = nullptr;
            for ( auto& l : ducks ) if ( l.category == category ) list = &l;
            if ( !list ) { ducks.push_back( { category, { } } ); list = &ducks.back( ); }
            list->entries.push_back( { id, 0.0f, time, db } );
            return id;
        }

        // 0x4F95B0: the entry with this id (searched in every list) gets duration = min( duration, elapsed ).
        void unduck( std::uint32_t id )
        {
            for ( auto& l : ducks )
                for ( auto& e : l.entries )
                    if ( e.id == id ) { e.duration = std::fmin( e.duration, e.elapsed ); return; }
        }

        // 0x4F97C0 (dt seconds): per category with entries, each entry's elapsed += dt; one past its duration is swapped
        // out (contributing 0 dB), the rest contribute their dB; the category's volume = 10 ^ (min dB x 0.05).
        void duck_update( float dt )
        {
            for ( auto& l : ducks )
            {
                if ( l.entries.empty( ) ) continue;
                float lowest = 0.0f;
                for ( std::size_t i = 0; i < l.entries.size( ); )
                {
                    duck_t& e = l.entries[ i ];
                    e.elapsed += dt;
                    float db = e.db;
                    if ( e.elapsed > e.duration )
                    {
                        db = 0.0f;
                        std::swap( l.entries[ i ], l.entries.back( ) );
                        l.entries.pop_back( );
                        lowest = std::fmin( lowest, db );
                        continue;   // the swapped-in entry is examined at the same index (retail decrements and loops)
                    }
                    lowest = std::fmin( lowest, db );
                    ++i;
                }
                events.category_volume( l.category.c_str( ), std::pow( 10.0f, lowest * 0.05f ) );
            }
        }

        // 0x4F9780 (dt seconds): the ducking, then FMOD's EventSystem::update; the music channel follows its category.
        void update( float dt )
        {
            duck_update( dt );
            events.update( dt * 1000.0f );
            if ( music_voice )
            {
                const float g = std::fmin( music_channel * events.category_gain( "music" ), 1.0f );
                const float m[ 4 ] = { g, 0.0f, 0.0f, g };   // a 2D stereo stream: straight through (sub_100A5610)
                mixer.set( music_voice, m, 1.0f );
                mixer.pause( music_voice, events.category_paused_chain( "music" ) );
            }
        }

        // ---- the music stream object (g_vugameutil +0x38: +0 asset, +4 sound, +8 subsound, +0xC channel) ----
        std::uint32_t music_voice = 0;     // the channel (g_vugameutil +0x44)
        float music_volume = 0.0f;         // g_vugameutil +0x48 (the track's level)
        float music_channel = 0.0f;        // the channel's own volume (Channel::setVolume)

        // 0x564510: stops and releases what was held, then opens the VuAudioStreamAsset (FMOD_OPENMEMORY |
        // FMOD_LOOP_NORMAL, its first subsound). False when the asset is missing.
        bool music_load( const std::string& name )
        {
            music_stop( );
            std::vector< std::uint8_t > bytes;
            if ( !events.read || !events.read( "VuAudioStreamAsset/" + name, bytes ) )
            {
                LOG_WARNING( "audio: music '%s' is not in the pack", name.c_str( ) );
                return false;
            }
            auto s = std::make_shared< celt_stream_t >( );
            if ( !s->open( name, std::move( bytes ) ) )
                return false;
            m_music_stream = s;
            return true;
        }

        // 0x564760: System::playSound( FMOD_CHANNEL_FREE, the subsound, paused = false ) on the "music" category's group.
        void music_play( )
        {
            if ( !m_music_stream ) return;
            music_voice = mixer.play_stream( m_music_stream, false );
            music_channel = 1.0f;
        }

        // Channel::setVolume on the music channel (0x4D2DE0's last call, End's tick 0x4BAB10); +0x48 is not touched.
        void music_set_volume( float v )
        {
            if ( music_voice )
                music_channel = v;
        }

        // Channel::isPlaying: a looping stream plays until stopped.
        bool music_playing( ) { return music_voice && mixer.playing( music_voice ); }

        // gameutil's stop / release (0x4D28C0 / 0x4D3100 / 0x564510's first half).
        void music_stop( )
        {
            if ( music_voice ) mixer.stop( music_voice );
            music_voice = 0;
            m_music_stream.reset( );
        }

    private:
        std::shared_ptr< celt_stream_t > m_music_stream;
    };
}
