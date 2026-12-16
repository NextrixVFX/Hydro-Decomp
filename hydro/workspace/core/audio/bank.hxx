#pragma once

// FMOD sample data in the pack.
//
// VuAudioBankAsset: a u32 size, then an FSB5 file run through FMOD's sample cipher (each byte bit-reversed, then XORed
// with the 16-byte key the engine hands FMOD_CREATESOUNDEXINFO::encryptionkey at 0x4DA40A). Every bank in the pack is
// codec 7, FMOD_SOUND_FORMAT_IMAADPCM.
// VuAudioStreamAsset: a u32 size, then a plain FSB5 file holding one CELT stream (codec 0x0C), opened by 0x564510 with
// FMOD_OPENMEMORY | FMOD_LOOP_NORMAL (2050) and played from its first subsound.
//
// FSB5 layout (version 1, a 0x3C-byte header) and the IMA / CELT framing follow vgmstream's fsb5.c, ima_decoder.c and
// celt_fsb_decoder.c, which decode these formats for thousands of FMOD titles:
//   header: "FSB5", version, samples, sample-header bytes, name bytes, data bytes, codec, ...; 0x3C bytes.
//   sample header (u64): bit 0 more chunks follow, bits 1..4 rate index, bits 5..6 channels (1 / 2 / 6 / 8), bits 7..33
//   the data offset / 32, bits 34..63 the frame count. A chunk word: bit 0 more follow, bits 1..24 size, bits 25..31 type
//   (1 channels u8, 2 rate u32, 3 loop start / end u32 frames).
//   IMA: Xbox IMA, 0x24 bytes per channel per block (s16 history, u8 step index, a pad byte, 32 data bytes) = 64 frames,
//   the header sample first, low nibble first, the block's last nibble unused. Stereo interleaves 4 data bytes per
//   channel; more channels use FMOD's own layout (all histories, then all step indices, then 2 bytes per channel).
//   CELT: frames of 512 samples at 44100 Hz, each "17 C3 0D F3" (big-endian), a u32 packet size, the packet. FMOD built
//   libcelt 0.11.0 (FSB_CELT_0_11_0_VERSION 0x80000010) in custom mode: celt_mode_create( 44100, 512 ) and a custom
//   decoder of the stream's channel count.

#include <workspace/utility/logger.hxx>

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

extern "C"
{
    struct CELTMode;
    struct CELTDecoder;
    CELTMode* celt_mode_create( std::int32_t Fs, int frame_size, int* error );
    void celt_mode_destroy( CELTMode* mode );
    CELTDecoder* celt_decoder_create_custom( const CELTMode* mode, int channels, int* error );
    void celt_decoder_destroy( CELTDecoder* st );
    int celt_decode( CELTDecoder* st, const unsigned char* data, int len, std::int16_t* pcm, int frame_size );
}

namespace audio
{
    // One decoded sample: interleaved 16-bit PCM.
    struct wave_t
    {
        int rate = 0;
        int channels = 0;
        int frames = 0;
        int loop_start = 0;            // FSB5 chunk 3 (frames); without one, the whole sample
        int loop_end = 0;              // inclusive, as FSB5 stores it
        std::vector< std::int16_t > pcm;
    };

    struct fsb5_sample_t
    {
        int rate = 0;
        int channels = 0;
        int frames = 0;
        int loop_start = 0;
        int loop_end = -1;
        std::uint32_t offset = 0;
        std::uint32_t size = 0;
    };

    struct fsb5_t
    {
        std::uint32_t codec = 0;
        std::vector< fsb5_sample_t > samples;
        const std::uint8_t* data = nullptr;   // the sample data block
    };

    inline std::uint32_t rd32( const std::uint8_t* p ) { std::uint32_t v; std::memcpy( &v, p, 4 ); return v; }

    inline bool fsb5_parse( const std::uint8_t* fsb, std::size_t size, fsb5_t& out )
    {
        if ( size < 0x3C || std::memcmp( fsb, "FSB5", 4 ) != 0 )
            return false;
        const std::uint32_t count = rd32( fsb + 8 ), headers = rd32( fsb + 12 ), names = rd32( fsb + 16 ), data = rd32( fsb + 20 );
        out.codec = rd32( fsb + 24 );
        const std::size_t data_at = 0x3C + static_cast< std::size_t >( headers ) + names;
        if ( count > 100000 || data_at + data > size )
            return false;
        static const int rates[ 11 ] = { 4000, 8000, 11000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 96000 };
        static const int channels[ 4 ] = { 1, 2, 6, 8 };
        std::size_t at = 0x3C;
        const std::size_t end = 0x3C + headers;
        out.samples.clear( );
        for ( std::uint32_t i = 0; i < count; ++i )
        {
            if ( at + 8 > end )
                return false;
            std::uint64_t mode;
            std::memcpy( &mode, fsb + at, 8 );
            at += 8;
            fsb5_sample_t s;
            s.frames = static_cast< int >( ( mode >> 34 ) & 0x3FFFFFFFu );
            s.offset = static_cast< std::uint32_t >( ( ( mode >> 7 ) & 0x07FFFFFFu ) << 5 );
            s.channels = channels[ ( mode >> 5 ) & 3 ];
            const unsigned r = static_cast< unsigned >( ( mode >> 1 ) & 0xF );
            s.rate = r < 11 ? rates[ r ] : 0;
            bool more = ( mode & 1 ) != 0;
            while ( more )
            {
                if ( at + 4 > end )
                    return false;
                const std::uint32_t word = rd32( fsb + at );
                const std::uint32_t type = ( word >> 25 ) & 0x7F, bytes = ( word >> 1 ) & 0xFFFFFF;
                more = ( word & 1 ) != 0;
                at += 4;
                if ( at + bytes > end )
                    return false;
                if ( type == 1 && bytes >= 1 )
                    s.channels = fsb[ at ];
                else if ( type == 2 && bytes >= 4 )
                    s.rate = static_cast< int >( rd32( fsb + at ) );
                else if ( type == 3 && bytes >= 8 )
                {
                    s.loop_start = static_cast< int >( rd32( fsb + at ) );
                    s.loop_end = static_cast< int >( rd32( fsb + at + 4 ) );
                }
                at += bytes;
            }
            out.samples.push_back( s );
        }
        for ( std::size_t i = 0; i < out.samples.size( ); ++i )
        {
            const std::uint32_t next = i + 1 < out.samples.size( ) ? out.samples[ i + 1 ].offset : data;
            out.samples[ i ].size = next > out.samples[ i ].offset ? next - out.samples[ i ].offset : 0;
        }
        out.data = fsb + data_at;
        return true;
    }

    // FSB4 (one bank in the pack, Stadium: an older FMOD toolchain's file under the same cipher). vgmstream's fsb.c:
    // a 0x30-byte header ("FSB4", samples, sample-header bytes, data bytes, version 0x40000, flags), then per sample a
    // u16 header size, a 30-byte name, frames, data bytes, loop start, loop end, mode, rate, volume, pan, priority, u16
    // channels (0x50 bytes; flag 2 = later samples keep only frames / bytes). Mode 0x00400000 = IMA ADPCM (Xbox IMA).
    // Flag 0x40 (MPEG_PADDED4) pads each sample's data to 0x20 bytes, which the IMA samples also follow.
    inline bool fsb4_parse( const std::uint8_t* fsb, std::size_t size, fsb5_t& out )
    {
        if ( size < 0x30 || std::memcmp( fsb, "FSB4", 4 ) != 0 )
            return false;
        const std::uint32_t count = rd32( fsb + 4 ), headers = rd32( fsb + 8 ), data = rd32( fsb + 12 ), flags = rd32( fsb + 20 );
        const std::size_t data_at = 0x30 + static_cast< std::size_t >( headers );
        if ( count > 100000 || data_at + data > size )
            return false;
        out.codec = 7;
        out.samples.clear( );
        std::size_t at = 0x30;
        std::uint32_t offset = 0;
        std::uint32_t mode = 0;
        int rate = 0, channels = 0;
        for ( std::uint32_t i = 0; i < count; ++i )
        {
            fsb5_sample_t s;
            std::size_t step;
            if ( ( flags & 2 ) && i > 0 )
            {
                if ( at + 8 > data_at ) return false;
                s.frames = static_cast< int >( rd32( fsb + at ) );
                s.size = rd32( fsb + at + 4 );
                step = 8;
            }
            else
            {
                if ( at + 0x50 > data_at ) return false;
                step = fsb[ at ] | ( fsb[ at + 1 ] << 8 );
                s.frames = static_cast< int >( rd32( fsb + at + 0x20 ) );
                s.size = rd32( fsb + at + 0x24 );
                s.loop_start = static_cast< int >( rd32( fsb + at + 0x28 ) );
                s.loop_end = static_cast< int >( rd32( fsb + at + 0x2C ) );
                mode = rd32( fsb + at + 0x30 );
                rate = static_cast< int >( rd32( fsb + at + 0x34 ) );
                channels = fsb[ at + 0x3E ] | ( fsb[ at + 0x3F ] << 8 );
                if ( step < 8 ) return false;
            }
            if ( !( mode & 0x00400000u ) )
                out.codec = 0;   // not IMA: the caller refuses the bank
            s.rate = rate;
            s.channels = channels;
            s.offset = offset;
            offset += s.size;
            if ( flags & 0x40 )
                offset = ( offset + 0x1F ) & ~0x1Fu;
            out.samples.push_back( s );
            at += step;
        }
        out.data = fsb + data_at;
        return true;
    }

    // The standard IMA expansion (shift-and-add, as vgmstream's std_ima_expand_nibble).
    inline void ima_expand( int& hist, int& index, int nibble )
    {
        static const int step[ 89 ] = {
            7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
            73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449,
            494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499,
            2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
            12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
        static const int adjust[ 16 ] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };
        const int s = step[ index ];
        int delta = s >> 3;
        if ( nibble & 1 ) delta += s >> 2;
        if ( nibble & 2 ) delta += s >> 1;
        if ( nibble & 4 ) delta += s;
        if ( nibble & 8 ) delta = -delta;
        hist += delta;
        if ( hist > 32767 ) hist = 32767;
        if ( hist < -32768 ) hist = -32768;
        index += adjust[ nibble & 15 ];
        if ( index < 0 ) index = 0;
        if ( index > 88 ) index = 88;
    }

    inline void ima_decode( const std::uint8_t* src, std::size_t size, int channels, int frames, std::vector< std::int16_t >& out )
    {
        out.clear( );
        if ( channels < 1 || channels > 8 || frames <= 0 )
            return;
        const std::size_t block = 0x24u * static_cast< std::size_t >( channels );
        const int blocks = static_cast< int >( size / block );
        out.assign( static_cast< std::size_t >( blocks ) * 64u * static_cast< std::size_t >( channels ), 0 );
        for ( int b = 0; b < blocks; ++b )
        {
            const std::uint8_t* p = src + static_cast< std::size_t >( b ) * block;
            for ( int ch = 0; ch < channels; ++ch )
            {
                int hist, index;
                if ( channels <= 2 )
                {
                    const int h = channels == 1 ? 0 : 4 * ch;
                    hist = static_cast< std::int16_t >( p[ h ] | ( p[ h + 1 ] << 8 ) );
                    index = static_cast< std::int8_t >( p[ h + 2 ] );
                }
                else
                {
                    hist = static_cast< std::int16_t >( p[ 2 * ch ] | ( p[ 2 * ch + 1 ] << 8 ) );
                    index = static_cast< std::int8_t >( p[ 2 * channels + 2 * ch ] );
                }
                if ( index < 0 ) index = 0;
                if ( index > 88 ) index = 88;
                std::int16_t* dst = out.data( ) + static_cast< std::size_t >( b ) * 64u * channels + ch;
                dst[ 0 ] = static_cast< std::int16_t >( hist );
                for ( int i = 1; i < 64; ++i )
                {
                    std::size_t at;
                    if ( channels == 1 )
                        at = 4 + ( i - 1 ) / 2;
                    else if ( channels == 2 )
                        at = 8 + 4 * ch + 8 * ( ( i - 1 ) / 8 ) + ( ( i - 1 ) % 8 ) / 2;
                    else
                        at = 4 * channels + 2 * ch + ( ( i - 1 ) / 4 ) * 2 * channels + ( ( i - 1 ) % 4 ) / 2;
                    const int nibble = ( ( i - 1 ) & 1 ) ? ( p[ at ] >> 4 ) & 0xF : p[ at ] & 0xF;
                    ima_expand( hist, index, nibble );
                    dst[ static_cast< std::size_t >( i ) * channels ] = static_cast< std::int16_t >( hist );
                }
            }
        }
        if ( static_cast< std::size_t >( frames ) * channels < out.size( ) )
            out.resize( static_cast< std::size_t >( frames ) * channels );
    }

    inline std::uint8_t bit_reverse( std::uint8_t x )
    {
        x = static_cast< std::uint8_t >( ( x & 0xF0 ) >> 4 | ( x & 0x0F ) << 4 );
        x = static_cast< std::uint8_t >( ( x & 0xCC ) >> 2 | ( x & 0x33 ) << 2 );
        return static_cast< std::uint8_t >( ( x & 0xAA ) >> 1 | ( x & 0x55 ) << 1 );
    }

    // A VuAudioBankAsset: decrypted, every sample decoded.
    struct bank_t
    {
        std::string name;
        std::vector< std::shared_ptr< const wave_t > > waves;

        bool load( const std::string& bank, const std::vector< std::uint8_t >& asset )
        {
            name = bank;
            waves.clear( );
            static const char key[ 17 ] = "gUGEwemu2Ec2!u&_";   // 0x4DA40A's FMOD_CREATESOUNDEXINFO::encryptionkey
            if ( asset.size( ) < 4 + 0x3C )
                return false;
            std::vector< std::uint8_t > fsb( asset.size( ) - 4 );
            for ( std::size_t i = 0; i < fsb.size( ); ++i )
                fsb[ i ] = static_cast< std::uint8_t >( bit_reverse( asset[ i + 4 ] ) ^ static_cast< std::uint8_t >( key[ i % 16 ] ) );
            fsb5_t f;
            if ( !fsb5_parse( fsb.data( ), fsb.size( ), f ) && !fsb4_parse( fsb.data( ), fsb.size( ), f ) )
            {
                LOG_WARNING( "audio: bank '%s' is not FSB5 / FSB4 after the cipher", bank.c_str( ) );
                return false;
            }
            if ( f.codec != 7 )
            {
                LOG_WARNING( "audio: bank '%s' codec %u is not IMA ADPCM", bank.c_str( ), f.codec );
                return false;
            }
            for ( const fsb5_sample_t& s : f.samples )
            {
                auto w = std::make_shared< wave_t >( );
                w->rate = s.rate;
                w->channels = s.channels;
                ima_decode( f.data + s.offset, s.size, s.channels, s.frames, w->pcm );
                w->frames = s.channels ? static_cast< int >( w->pcm.size( ) / s.channels ) : 0;
                w->loop_start = s.loop_start;
                w->loop_end = s.loop_end >= 0 ? s.loop_end : w->frames - 1;
                waves.push_back( std::move( w ) );
            }
            return true;
        }
    };

    // A VuAudioStreamAsset: CELT frames decoded as the mixer pulls them. Loops from the end to the start
    // (FMOD_LOOP_NORMAL over the whole stream; the decoder is reset there, as vgmstream's seek does).
    struct celt_stream_t
    {
        std::vector< std::uint8_t > file;
        const std::uint8_t* data = nullptr;
        std::size_t size = 0;
        int channels = 0;
        int frames = 0;
        std::size_t at = 0;
        int played = 0;
        CELTMode* mode = nullptr;
        CELTDecoder* decoder = nullptr;
        std::int16_t block[ 512 * 2 ] = { };
        int block_n = 0, block_at = 0;

        ~celt_stream_t( ) { close( ); }

        void close( )
        {
            if ( decoder ) celt_decoder_destroy( decoder );
            if ( mode ) celt_mode_destroy( mode );
            decoder = nullptr;
            mode = nullptr;
        }

        bool open( const std::string& name, std::vector< std::uint8_t > asset )
        {
            file = std::move( asset );
            fsb5_t f;
            if ( file.size( ) < 4 || !fsb5_parse( file.data( ) + 4, file.size( ) - 4, f ) || f.samples.empty( ) )
            {
                LOG_WARNING( "audio: stream '%s' is not FSB5", name.c_str( ) );
                return false;
            }
            if ( f.codec != 0x0C || f.samples[ 0 ].channels > 2 )
            {
                LOG_WARNING( "audio: stream '%s' codec %u / %d channels is not 1-2 channel CELT", name.c_str( ), f.codec, f.samples[ 0 ].channels );
                return false;
            }
            channels = f.samples[ 0 ].channels;
            frames = f.samples[ 0 ].frames;
            data = f.data + f.samples[ 0 ].offset;
            size = f.samples[ 0 ].size;
            return restart( );
        }

        bool restart( )
        {
            close( );
            int error = 0;
            mode = celt_mode_create( 44100, 512, &error );
            if ( !mode || error )
                return false;
            decoder = celt_decoder_create_custom( mode, channels, &error );
            if ( !decoder || error )
                return false;
            at = 0;
            played = 0;
            block_n = block_at = 0;
            return true;
        }

        bool next_block( )
        {
            if ( at + 8 > size || played >= frames )
                return false;
            const std::uint8_t* p = data + at;
            const std::uint32_t magic = ( std::uint32_t( p[ 0 ] ) << 24 ) | ( std::uint32_t( p[ 1 ] ) << 16 ) | ( std::uint32_t( p[ 2 ] ) << 8 ) | p[ 3 ];
            const std::uint32_t packet = rd32( p + 4 );
            if ( magic != 0x17C30DF3u || packet == 0 || packet > 0x200u || at + 8 + packet > size )
                return false;
            // libcelt 0.11's celt_decode answers CELT_OK (0) and always writes frame_size samples.
            if ( celt_decode( decoder, p + 8, static_cast< int >( packet ), block, 512 ) != 0 )
                return false;
            at += 8 + packet;
            block_n = frames - played < 512 ? frames - played : 512;
            block_at = 0;
            played += block_n;
            return true;
        }

        // Reads `n` frames as stereo float; loops forever (FMOD_LOOP_NORMAL). Answers false when the stream is broken.
        bool read( float* out, int n )
        {
            for ( int i = 0; i < n; ++i )
            {
                if ( block_at >= block_n )
                {
                    if ( !next_block( ) )
                    {
                        if ( !restart( ) || !next_block( ) )
                        {
                            std::memset( out + 2 * i, 0, sizeof( float ) * 2 * ( n - i ) );
                            return false;
                        }
                    }
                }
                const std::int16_t* s = block + block_at * channels;
                out[ 2 * i ] = s[ 0 ] / 32768.0f;
                out[ 2 * i + 1 ] = ( channels > 1 ? s[ 1 ] : s[ 0 ] ) / 32768.0f;
                ++block_at;
            }
            return true;
        }
    };
}
