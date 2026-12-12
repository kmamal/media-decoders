{
    'variables': {
        'werror%': 0,
        'sanitize%': '',
    },
    'targets': [
        {
            'target_name': 'media_decoders',
            'sources': [
                'src/native/module.cpp',
                'src/native/byte-source.cpp',
                'src/native/byte-source-state.cpp',
                'src/native/file-core.cpp',
                'src/native/file-demuxer.cpp',
                'src/native/file-scheduler.cpp',
                'src/native/stall-monitor.cpp',
                'src/native/timeline-controller.cpp',
                'src/native/event-queue.cpp',
                'src/native/file-binding.cpp',
                'src/native/file-info.cpp',
                'src/native/log-capture.cpp',
                'src/native/codec.cpp',
                'src/native/threaded-decoder.cpp',
                'src/native/inline-decoder.cpp',
                'src/native/track.cpp',
                'src/native/track-set.cpp',
                'src/native/video-track.cpp',
                'src/native/video-track-frames.cpp',
                'src/native/audio-track.cpp',
                'src/native/silent-track.cpp',
                'src/native/audio-pipeline.cpp',
                'src/native/video-output.cpp',
                'src/native/feed-link.cpp',
                'src/native/audio-feed-writer.cpp',
                'src/native/audio-primary.cpp',
                'src/native/ring-writer.cpp',
                'src/native/feed.cpp',
                'src/native/feed-binding.cpp',
                'src/native/audio-feed.cpp',
                'src/native/audio-feed-reader-core.cpp',
                'src/native/time-stretcher.cpp',
                'src/native/audio-feed-reader.cpp',
                'src/native/pcm-feed-writer.cpp',
                'src/native/video-feed.cpp',
                'src/native/video-feed-writer.cpp',
                'src/native/video-feed-reader-core.cpp',
                'src/native/video-feed-reader.cpp',
                'src/native/media-input.cpp',
                'src/native/resampler.cpp',
                'src/native/audio-trim.cpp',
            ],
            'dependencies': [
                "<!(node -p \"require('node-addon-api').targets\"):node_addon_api_except",
            ],
            'defines': [
                # Node-API 9, which every supported Node.js (v22.16.0 and later) has
                'NAPI_VERSION=9',
                'NODE_ADDON_API_DISABLE_DEPRECATED',
                'NODE_API_SWALLOW_UNTHROWABLE_EXCEPTIONS',
            ],
            'cflags': ['-Wall', '-Wextra'],
            'conditions': [
                [
                    'werror == 1', {
                        'cflags': ['-Werror'],
                        'xcode_settings': {
                            'GCC_TREAT_WARNINGS_AS_ERRORS': 'YES',
                        },
                        'msvs_settings': {
                            'VCCLCompilerTool': {
                                'WarnAsError': 'true',
                            },
                        },
                    }
                ],
                [
                    'sanitize != ""', {
                        'cflags': ['-fsanitize=<(sanitize)', '-fno-omit-frame-pointer', '-g'],
                        'ldflags': ['-fsanitize=<(sanitize)'],
                        'xcode_settings': {
                            'OTHER_CFLAGS': ['-fsanitize=<(sanitize)', '-fno-omit-frame-pointer', '-g'],
                            'OTHER_LDFLAGS': ['-fsanitize=<(sanitize)'],
                        },
                    }
                ],
                [
                    'sanitize == "thread" and OS != "mac" and OS != "win"', {
                        'cflags': ['-Wno-tsan'],
                    }
                ],
                [
                    'OS == "linux" or OS == "freebsd" or OS == "openbsd" or OS == "netbsd"', {
                        'cflags_cc': ['-std=c++17'],
                        'include_dirs': ['$(FFMPEG_INC)'],
                        'libraries': [
                            '-L$(FFMPEG_LIB)',
                            '-lavformat',
                            '-lavcodec',
                            '-lswscale',
                            '-lswresample',
                            '-lavutil',
                        ],
                        'link_settings': {
                            'libraries': ["-Wl,-rpath,'$$ORIGIN'"],
                        },
                    }
                ],
                [
                    'OS == "mac"', {
                        'xcode_settings': {
                            'OTHER_CFLAGS': ['-std=c++17'],
                            'WARNING_CFLAGS': ['-Wall', '-Wextra'],
                            'MACOSX_DEPLOYMENT_TARGET': '11.0',
                        },
                        'include_dirs': ['$(FFMPEG_INC)'],
                        'libraries': [
                            '-L$(FFMPEG_LIB)',
                            '-lavformat',
                            '-lavcodec',
                            '-lswscale',
                            '-lswresample',
                            '-lavutil',
                        ],
                        'link_settings': {
                            'libraries': ['-Wl,-rpath,@loader_path'],
                        },
                    }
                ],
                [
                    'OS == "win"', {
                        'msvs_settings': {
                            'VCCLCompilerTool': {
                                'AdditionalOptions': ['-std:c++17'],
                                'WarningLevel': '4',
                                'DisableSpecificWarnings': ['4127', '4244'],
                            },
                        },
                        'include_dirs': ['<!(echo %FFMPEG_INC%)'],
                        'libraries': [
                            '-l<!(echo %FFMPEG_LIB%)\\avformat.lib',
                            '-l<!(echo %FFMPEG_LIB%)\\avcodec.lib',
                            '-l<!(echo %FFMPEG_LIB%)\\swscale.lib',
                            '-l<!(echo %FFMPEG_LIB%)\\swresample.lib',
                            '-l<!(echo %FFMPEG_LIB%)\\avutil.lib',
                        ],
                    }
                ],
            ],
        }
    ],
}
