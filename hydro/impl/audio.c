/* The audio device: miniaudio (third_party/miniaudio, public domain / MIT-0) opened as a plain stereo float playback
 * device at the system's native rate. miniaudio picks WASAPI on Windows, CoreAudio on macOS and ALSA / PulseAudio /
 * JACK on Linux, so this file is the whole platform layer: everything above it (bank / stream decoding, the FMOD event
 * runtime, the mix) is platform independent and only ever sees `hydro_audio_pull`. Only the device code is compiled. */

#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#include "../../third_party/miniaudio/miniaudio.h"

typedef void ( *hydro_audio_pull )( void* user, float* stereo, unsigned frames );

static ma_device g_device;
static int g_open = 0;
static hydro_audio_pull g_pull = 0;
static void* g_user = 0;

static void hydro_audio_callback( ma_device* device, void* output, const void* input, ma_uint32 frames )
{
    ( void )device;
    ( void )input;
    if ( g_pull )
        g_pull( g_user, ( float* )output, frames );
}

/* Answers the device's sample rate, 0 when no device opened. */
unsigned hydro_audio_open( hydro_audio_pull pull, void* user )
{
    ma_device_config config;
    if ( g_open )
        return g_device.sampleRate;
    config = ma_device_config_init( ma_device_type_playback );
    config.playback.format = ma_format_f32;
    config.playback.channels = 2;
    config.sampleRate = 0;              /* the device's own rate */
    config.dataCallback = hydro_audio_callback;
    g_pull = pull;
    g_user = user;
    if ( ma_device_init( 0, &config, &g_device ) != MA_SUCCESS )
        return 0;
    if ( ma_device_start( &g_device ) != MA_SUCCESS )
    {
        ma_device_uninit( &g_device );
        return 0;
    }
    g_open = 1;
    return g_device.sampleRate;
}

void hydro_audio_close( void )
{
    if ( !g_open )
        return;
    ma_device_uninit( &g_device );
    g_open = 0;
    g_pull = 0;
}
