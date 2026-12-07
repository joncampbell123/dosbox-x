AM_CPPFLAGS = -I$(top_srcdir)/include -I$(top_srcdir)/src/kiosk -I$(top_srcdir)/src/libs/sqlite3 -I$(top_srcdir)/src/libs/imgui -I$(top_srcdir)/src/libs/imgui/backends -I$(top_srcdir)/src/libs/stb

noinst_LIBRARIES = libkiosk.a
libkiosk_a_SOURCES = kiosk_main.cpp kiosk_main.h kiosk_types.h kiosk_frontend.h kiosk_context.h \
                     kiosk_core.cpp kiosk_core.h \
                     kiosk_db.cpp kiosk_db.h \
                     kiosk_host.cpp kiosk_host.h \
                     ui/kiosk_ui.cpp ui/kiosk_ui.h \
                     ui/input_router.cpp ui/input_router.h \
                     ui/view_watchdog.cpp ui/view_watchdog.h \
                     ui/view_carousel.cpp ui/view_carousel.h \
                     ui/carousel/carousel_internal.h \
                     ui/carousel/carousel_jobs.cpp ui/carousel/carousel_data.cpp \
                     ui/carousel/carousel_grid.cpp ui/carousel/carousel_media_tab.cpp \
                     ui/carousel/carousel_modals.cpp ui/carousel/carousel_file_picker.cpp \
                     ui/view_wizard.cpp ui/view_wizard.h \
                     ui/view_disk_caddy.cpp ui/view_disk_caddy.h \
                     ui/runtime_overlay.cpp ui/runtime_overlay.h \
                     emu_bridge/kiosk_media_bridge.cpp emu_bridge/kiosk_media_bridge.h \
                     machine/archetypes.cpp machine/archetypes.h \
                     machine/config_synthesizer.cpp machine/config_synthesizer.h \
                     machine/boot_injector.cpp machine/boot_injector.h machine/kioskext_bin.h \
                     fs/fat_volume.cpp fs/fat_volume.h \
                     ingest/signature_matcher.cpp ingest/signature_matcher.h \
                     ingest/image_crawler.cpp ingest/image_crawler.h \
                     ingest/conf_translator.cpp ingest/conf_translator.h \
                     ingest/archive_importer.cpp ingest/archive_importer.h \
                     ingest/usb_bridge.cpp ingest/usb_bridge.h \
                     ingest/media_inspector.cpp ingest/media_inspector.h \
                     ingest/archive/import_util.cpp ingest/archive/import_util.h \
                     ingest/archive/json_fields.cpp ingest/archive/json_fields.h \
                     ingest/archive/process_runner.cpp ingest/archive/process_runner.h \
                     ingest/archive/zip_reader.cpp ingest/archive/source_unpack.cpp \
                     ingest/archive/metadata_harvest.cpp ingest/archive/ico_to_png.cpp \
                     ingest/archive/media_normalizer.cpp ingest/archive/hdd_inject.cpp \
                     services/job_worker.cpp services/job_worker.h \
                     services/library_service.cpp services/library_service.h
