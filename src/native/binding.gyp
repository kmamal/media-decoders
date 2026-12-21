{
    'variables': {
        'werror%': 0,
        'sanitize%': '',
    },
    'targets': [
        {
            'target_name': 'media_decoders',
            'sources': [
                'module.cpp',
                'byte-source.cpp',
                'byte-source-state.cpp',
                'file-core.cpp',
                'file-demuxer.cpp',
                'file-scheduler.cpp',
                'stall-monitor.cpp',
                'timeline-controller.cpp',
                'event-queue.cpp',
                'file-binding.cpp',
                'file-info.cpp',
                'log-capture.cpp',
                'codec.cpp',
                'threaded-decoder.cpp',
                'inline-decoder.cpp',
                'track.cpp',
                'track-set.cpp',
                'video-track.cpp',
                'video-track-frames.cpp',
                'audio-track.cpp',
                'silent-track.cpp',
                'audio-pipeline.cpp',
                'video-output.cpp',
                'feed-link.cpp',
                'audio-feed-writer.cpp',
                'audio-primary.cpp',
                'ring-writer.cpp',
                'feed.cpp',
                'feed-binding.cpp',
                'audio-feed.cpp',
                'audio-feed-reader-core.cpp',
                'time-stretcher.cpp',
                'audio-feed-reader.cpp',
                'pcm-feed-writer.cpp',
                'video-feed.cpp',
                'video-feed-writer.cpp',
                'video-feed-reader-core.cpp',
                'video-feed-reader.cpp',
                'media-input.cpp',
                'resampler.cpp',
                'audio-trim.cpp',
            ],
            'include_dirs': [
                "<!(node -p \"require('node-addon-api').include_dir\")",
            ],
            'defines': [
                # Node-API 9, which every supported Node.js (v22.16.0 and later) has
                'NAPI_VERSION=9',
                'NODE_ADDON_API_DISABLE_DEPRECATED',
                'NODE_API_SWALLOW_UNTHROWABLE_EXCEPTIONS',
                'NAPI_CPP_EXCEPTIONS',
            ],
            'cflags': ['-Wall', '-Wextra'],
            'cflags!': ['-fno-exceptions'],
            'cflags_cc!': ['-fno-exceptions'],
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
                            'GCC_ENABLE_CPP_EXCEPTIONS': 'YES',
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
                        'defines': ['_HAS_EXCEPTIONS=1'],
                        'msvs_settings': {
                            'VCCLCompilerTool': {
                                'ExceptionHandling': 1,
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
