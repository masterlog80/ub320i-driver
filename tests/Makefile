CC ?= cc
PYTHON ?= python3
CFLAGS ?= -O2 -std=c11 -Wall -Wextra -Werror -pedantic

.PHONY: all test clean

all: test_ub320i_firmware test_ub320i_protocol test_ub320i_transport test_ub320i_startup test_ub320i_crypto test_ub320i_stream test_ub320i_bulk_framer test_ub320i_bulk_framer_capture test_ub320i_bridge test_ub320i_tuner test_ub320i_stream_queue test_ub320i_stream_order test_ub320i_frontend_status test_ub320i_bulk_pipeline test_ub320i_stream_lifecycle test_ub320i_pid_property test_ub320i_pid_list_property test_ub320i_pid_filter_set test_ub320i_callback_recovery test_ub320i_callback_executor test_ub320i_callback_buffer test_ub320i_callback_channel test_ub320i_callback_handler test_ub320i_ts_packet test_ub320i_ts_monitor test_ub320i_ts_sink test_ub320i_feed_manager test_ub320i_dvb_feed_owner test_ub320i_stream_mode test_ub320i_dvb_gate test_ub320i_tune_debug test_ub320i_ts_oracle test_ub320i_xor_capture test_ub320i_ts_util test_ub320i_ts_pat

test_ub320i_firmware: test_ub320i_firmware.c ../kernel/ub320i_firmware.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_firmware.c

test_ub320i_protocol: test_ub320i_protocol.c ../kernel/ub320i_protocol.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_protocol.c

test_ub320i_transport: test_ub320i_transport.c ../kernel/ub320i_transport.h ../kernel/ub320i_protocol.h ../kernel/ub320i_callback_predicate.h ../kernel/ub320i_callback_recovery.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_transport.c

test_ub320i_startup: test_ub320i_startup.c ../kernel/ub320i_startup.h ../kernel/ub320i_crypto.h ../kernel/ub320i_transport.h ../kernel/ub320i_protocol.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_startup.c

test_ub320i_crypto: test_ub320i_crypto.c ../kernel/ub320i_crypto.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_crypto.c

test_ub320i_stream: test_ub320i_stream.c ../kernel/ub320i_stream.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_stream.c

test_ub320i_bulk_framer: test_ub320i_bulk_framer.c ../kernel/ub320i_bulk_framer.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_bulk_framer.c

test_ub320i_bulk_framer_capture: test_ub320i_bulk_framer_capture.c ../kernel/ub320i_bulk_framer.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_bulk_framer_capture.c

test_ub320i_bridge: test_ub320i_bridge.c ../kernel/ub320i_bridge.h ../kernel/ub320i_transport.h ../kernel/ub320i_protocol.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_bridge.c

test_ub320i_tuner: test_ub320i_tuner.c ../kernel/ub320i_tuner.h ../kernel/ub320i_transport.h ../kernel/ub320i_protocol.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_tuner.c

test_ub320i_stream_queue: test_ub320i_stream_queue.c ../kernel/ub320i_stream_queue.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_stream_queue.c

test_ub320i_stream_order: test_ub320i_stream_order.c ../kernel/ub320i_stream_order.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_stream_order.c

test_ub320i_frontend_status: test_ub320i_frontend_status.c ../kernel/ub320i_frontend_status.h ../kernel/ub320i_transport.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_frontend_status.c

test_ub320i_bulk_pipeline: test_ub320i_bulk_pipeline.c ../kernel/ub320i_bulk_pipeline.h ../kernel/ub320i_bulk_framer.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_bulk_pipeline.c

test_ub320i_stream_lifecycle: test_ub320i_stream_lifecycle.c ../kernel/ub320i_stream_lifecycle.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_stream_lifecycle.c

test_ub320i_pid_property: test_ub320i_pid_property.c ../kernel/ub320i_pid_property.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_pid_property.c

test_ub320i_pid_list_property: test_ub320i_pid_list_property.c ../kernel/ub320i_pid_list_property.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_pid_list_property.c


test_ub320i_pid_filter_set: test_ub320i_pid_filter_set.c ../kernel/ub320i_pid_filter_set.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_pid_filter_set.c

test_ub320i_callback_recovery: test_ub320i_callback_recovery.c ../kernel/ub320i_callback_recovery.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_callback_recovery.c

test_ub320i_callback_buffer: test_ub320i_callback_buffer.c ../kernel/ub320i_callback_buffer.h ../kernel/ub320i_callback_recovery.h ../kernel/ub320i_callback_channel.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_callback_buffer.c

test_ub320i_callback_channel: test_ub320i_callback_channel.c ../kernel/ub320i_callback_channel.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_callback_channel.c

test_ub320i_callback_handler: test_ub320i_callback_handler.c ../kernel/ub320i_callback_handler.h ../kernel/ub320i_callback_channel.h ../kernel/ub320i_callback_buffer.h ../kernel/ub320i_callback_predicate.h ../kernel/ub320i_callback_executor.h ../kernel/ub320i_callback_recovery.h ../kernel/ub320i_transport.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_callback_handler.c

test_ub320i_callback_executor: test_ub320i_callback_executor.c ../kernel/ub320i_callback_executor.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_callback_executor.c

test_ub320i_ts_packet: test_ub320i_ts_packet.c ../kernel/ub320i_ts_packet.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_ts_packet.c

test_ub320i_ts_monitor: test_ub320i_ts_monitor.c ../kernel/ub320i_ts_monitor.h ../kernel/ub320i_ts_packet.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_ts_monitor.c

test_ub320i_ts_sink: test_ub320i_ts_sink.c ../kernel/ub320i_ts_sink.h ../kernel/ub320i_ts_monitor.h ../kernel/ub320i_ts_packet.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_ts_sink.c

test_ub320i_feed_manager: test_ub320i_feed_manager.c ../kernel/ub320i_feed_manager.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_feed_manager.c


test_ub320i_dvb_feed_owner: test_ub320i_dvb_feed_owner.c ../kernel/ub320i_dvb_feed_owner.h ../kernel/ub320i_feed_manager.h ../kernel/ub320i_pid_filter_set.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_dvb_feed_owner.c

test_ub320i_stream_mode: test_ub320i_stream_mode.c ../kernel/ub320i_stream_mode.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_stream_mode.c

test_ub320i_dvb_gate: test_ub320i_dvb_gate.c ../kernel/ub320i_dvb_gate.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_dvb_gate.c

test_ub320i_ts_pat: test_ub320i_ts_pat.c ../kernel/ub320i_ts_pat.h ../kernel/ub320i_ts_oracle.h ../kernel/ub320i_ts_sink.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_ts_pat.c

test_ub320i_ts_util: test_ub320i_ts_util.c ../tools/ub320i_ts_util.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_ts_util.c

test_ub320i_xor_capture: test_ub320i_xor_capture.c ../kernel/ub320i_stream.h ../kernel/ub320i_stream_mode.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_xor_capture.c

test_ub320i_ts_oracle: test_ub320i_ts_oracle.c ../kernel/ub320i_ts_oracle.h ../kernel/ub320i_ts_sink.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_ts_oracle.c

test_ub320i_tune_debug: test_ub320i_tune_debug.c ../kernel/ub320i_tune_debug.h ../kernel/ub320i_tuner.h ../kernel/ub320i_frontend_status.h ../kernel/ub320i_transport.h ../kernel/ub320i_protocol.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_tune_debug.c

test: all
	./test_ub320i_firmware
	./test_ub320i_protocol
	./test_ub320i_transport
	./test_ub320i_startup
	./test_ub320i_crypto
	./test_ub320i_stream
	./test_ub320i_bulk_framer
	./test_ub320i_bridge
	./test_ub320i_tuner
	./test_ub320i_stream_queue
	./test_ub320i_stream_order
	./test_ub320i_frontend_status
	./test_ub320i_bulk_pipeline
	./test_ub320i_stream_lifecycle
	./test_ub320i_pid_property
	./test_ub320i_pid_list_property
	./test_ub320i_pid_filter_set
	./test_ub320i_callback_recovery
	./test_ub320i_callback_buffer
	./test_ub320i_callback_channel
	./test_ub320i_callback_handler
	./test_ub320i_callback_executor
	./test_ub320i_ts_packet
	./test_ub320i_ts_monitor
	./test_ub320i_ts_sink
	./test_ub320i_feed_manager
	./test_ub320i_dvb_feed_owner
	./test_ub320i_stream_mode
	./test_ub320i_dvb_gate
	./test_ub320i_tune_debug
	./test_ub320i_ts_oracle
	./test_ub320i_xor_capture
	./test_ub320i_ts_util
	./test_ub320i_ts_pat
	sh test_provision_ap_key.sh
	sh test_ub320i_dvb_up.sh
	sh test_install_layout.sh
	sh test_docker_image_script.sh
	sh test_no_personal_data.sh
	$(PYTHON) test_ub320i_bulk_capture.py
	$(PYTHON) test_ub320i_ts.py
	$(PYTHON) test_ub320i_control_order.py
	$(PYTHON) test_ub320i_exp.py
	$(PYTHON) test_ub320i_capture_xor.py
	$(PYTHON) test_ub320i_capture_tool.py
	$(PYTHON) test_ub320i_userspace_protocol.py
	$(PYTHON) test_ub320i_userspace_ts.py
	$(PYTHON) test_ub320i_userspace_cli.py
	$(PYTHON) test_ub320i_userspace_http.py
	$(PYTHON) test_ub320i_userspace_daemon.py
	$(PYTHON) test_ub320i_userspace_stall.py
	$(PYTHON) test_ub320i_userspace_tscheck.py
	$(PYTHON) test_readme_commands.py
	$(PYTHON) test_personal_data_guard.py

clean:
	rm -f test_ub320i_firmware test_ub320i_protocol test_ub320i_transport test_ub320i_startup test_ub320i_crypto test_ub320i_stream test_ub320i_bulk_framer test_ub320i_bulk_framer_capture test_ub320i_bridge test_ub320i_tuner test_ub320i_stream_queue test_ub320i_stream_order test_ub320i_frontend_status test_ub320i_bulk_pipeline test_ub320i_stream_lifecycle test_ub320i_pid_property test_ub320i_pid_list_property test_ub320i_pid_filter_set test_ub320i_callback_recovery test_ub320i_callback_executor test_ub320i_callback_buffer test_ub320i_callback_channel test_ub320i_callback_handler test_ub320i_ts_packet test_ub320i_ts_monitor test_ub320i_ts_sink test_ub320i_feed_manager test_ub320i_dvb_feed_owner test_ub320i_stream_mode test_ub320i_dvb_gate test_ub320i_tune_debug test_ub320i_ts_oracle test_ub320i_xor_capture test_ub320i_ts_util test_ub320i_ts_pat
