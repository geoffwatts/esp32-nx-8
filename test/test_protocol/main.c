/*
 * Host test runner.
 *
 * These cover the parts of the protocol that are pure logic and therefore
 * testable without a panel, a bus, or an ESP32: the checksum, the frame
 * decoder, the partition byte layout, and the arming decision. That last one
 * is the reason this exists -- the disarm message is "code + off", so a mistake
 * there arms someone's house instead of disarming it.
 */

#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

/* test_crc.c */
void test_crc_matches_a_captured_poll(void);
void test_crc_matches_a_captured_ack(void);
void test_crc_of_nothing_is_zero(void);
void test_crc_detects_transposed_bytes(void);
void test_crc_detects_a_single_flipped_bit(void);

/* test_decode.c */
void test_decodes_a_single_symbol(void);
void test_decodes_a_whole_captured_message(void);
void test_ninth_bit_marks_a_message_start(void);
void test_merged_runs_decode_the_same(void);
void test_inverted_wiring_decodes_the_same(void);
void test_tolerates_skewed_bit_timing(void);
void test_idle_completes_a_symbol_ending_in_ones(void);
void test_stop_bit_low_is_a_framing_error(void);
void test_resynchronises_after_a_framing_error(void);
void test_idle_high_alone_emits_nothing(void);
void test_reset_drops_a_partial_symbol(void);

/* test_arming.c */
void test_never_disarms_an_already_disarmed_panel(void);
void test_disarms_an_armed_panel(void);
void test_does_not_disarm_without_a_code(void);
void test_arms_away_when_ready(void);
void test_arms_stay_when_ready(void);
void test_r128_stay_never_falls_back_to_the_legacy_button(void);
void test_r128_stay_path_keeps_away_and_pin_disarm(void);
void test_r128_stay_frame_matches_the_touchnav_partial_capture(void);
void test_r128_stay_result_waits_for_the_final_panel_state(void);
void test_does_not_arm_when_not_ready(void);
void test_disarms_even_when_not_ready(void);
void test_ready_gate_on_disarm_can_be_restored(void);
void test_nothing_to_do_when_already_in_the_requested_state(void);
void test_does_not_resend_an_acknowledged_target(void);
void test_gives_up_after_the_retry_limit(void);
void test_retries_below_the_limit(void);
void test_clears_a_target_the_panel_has_already_reached(void);
void test_does_not_switch_between_armed_modes(void);

/* test_partition.c */
void test_disarmed_and_ready(void);
void test_armed_away(void);
void test_armed_stay(void);
void test_alarm_wins_over_armed_state(void);
void test_entry_delay_reports_pending(void);
void test_exit_delay_reports_arming(void);
void test_transition_flags_clear_stable(void);
void test_zone_bitmap_first_byte(void);
void test_zone_bitmap_respects_the_zone_count(void);
void test_ha_state_names_are_the_ones_home_assistant_expects(void);

/* test_survey.c */
void test_address_indexing(void);
void test_untouched_bus_is_all_free(void);
void test_answering_keypad_is_taken(void);
void test_silent_keypad_is_orphaned_not_free(void);
void test_one_poll_is_not_enough_to_claim_occupancy(void);
void test_picks_the_first_gap(void);
void test_keeps_an_address_that_is_still_ours(void);
void test_reclaims_our_own_orphaned_address(void);
void test_does_not_steal_someone_elses_orphaned_address(void);
void test_moves_when_our_address_was_taken_over(void);
void test_reports_no_address_when_the_bus_is_full(void);
void test_reply_credits_only_the_most_recent_poll(void);
void test_no_resurvey_just_after_boot(void);
void test_resurvey_once_we_have_been_quiet_long_enough(void);
void test_no_resurvey_when_the_bus_is_silent(void);
void test_no_resurvey_when_no_other_keypad_is_polled(void);
void test_no_resurvey_while_still_being_polled(void);
void test_no_resurvey_twice_in_quick_succession(void);

void test_short_form_header_is_two_bytes(void);
void test_long_form_header_is_three_bytes(void);
void test_base_type_strips_the_flag(void);
void test_ordinary_messages_are_printed_whole(void);
void test_pin_echo_payload_is_hidden_entirely(void);
void test_long_form_code_bytes_are_hidden_but_the_function_is_not(void);
void test_short_form_code_bytes_shift_with_the_header(void);
void test_no_code_byte_is_ever_left_visible(void);

void test_disarm_during_exit_delay_is_actually_sent(void);
void test_disarm_during_entry_delay_is_actually_sent(void);
void test_stable_panel_matching_the_target_still_does_nothing(void);
void test_mid_transition_never_disarms_a_disarmed_panel(void);
void test_mid_transition_does_not_undo_a_keypad_action(void);
void test_mid_transition_still_respects_the_retry_limit(void);

void test_idle_flushes_against_the_idle_level(void);
void test_idle_with_nothing_in_flight_emits_nothing(void);
void test_idle_is_polarity_independent(void);

void test_location_data_is_hidden_but_its_identity_is_not(void);
void test_a_read_request_is_printed_whole(void);

/* test_history.c */
void test_r128_history_reads_the_advertised_index(void);
void test_r128_history_decodes_touchnav_entries(void);
void test_r128_history_rejects_invalid_entries(void);
void test_r128_history_payload_is_hidden_in_traces(void);
void test_the_program_code_in_a_location_window_is_hidden(void);

void test_parses_a_feature_selection_location(void);
void test_parses_a_numeric_location(void);
void test_rejects_a_truncated_reply(void);
void test_builds_the_captured_read_request(void);
void test_builds_the_captured_write(void);
void test_a_write_preserves_the_spillover_tail(void);
void test_refuses_to_edit_the_neighbours(void);
void test_segment_bounds_follow_the_location(void);
void test_an_unedited_round_trip_is_byte_identical(void);

void test_table_matches_what_the_panel_reported(void);
void test_known_nx6v2_locations(void);
void test_the_two_panels_disagree(void);
void test_every_entry_is_plausible(void);
void test_table_is_sorted_and_unique(void);
void test_unknown_locations_return_null(void);
void test_model_names_round_trip(void);

void test_bit_names_match_the_manual(void);
void test_expander_trouble_bit_is_documented(void);
void test_both_panels_have_bit_text(void);
void test_undocumented_bits_return_null(void);

void test_entry_and_exit_time_ranges(void);
void test_siren_time_range_is_not_the_default(void);
void test_bit_settings_resolve_to_the_right_bit(void);
void test_setting_names_are_unique_and_findable(void);
void test_lookup_is_case_insensitive_and_safe(void);

void test_every_documented_location_has_a_setting(void);
void test_every_setting_fits_its_location(void);
void test_zone_type_bits_apply_across_the_whole_range(void);
void test_pattern_described_ranges_are_present(void);
void test_multi_column_bit_tables_are_read(void);

void test_the_program_code_locations_are_locked(void);
void test_ordinary_locations_are_not_locked(void);
void test_the_reliance_locks_its_own_program_code(void);
void test_r128_table_matches_what_the_panel_reported(void);
void test_r128_zone_types_by_name(void);
void test_r128_shared_bit_names(void);
void test_r128_names_parse(void);

void test_parse_records_how_much_was_fetched(void);
void test_a_long_location_declares_more_than_one_window(void);
void test_set_segment_still_refuses_past_the_window(void);

void test_the_master_user_slot_is_locked(void);
void test_ordinary_user_slots_are_not_locked(void);

void test_all_panels_have_tables(void);
void test_the_original_family_panels_differ(void);
void test_the_v2_panels_share_one_map(void);
void test_every_panel_name_round_trips(void);

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_crc_matches_a_captured_poll);
    RUN_TEST(test_crc_matches_a_captured_ack);
    RUN_TEST(test_crc_of_nothing_is_zero);
    RUN_TEST(test_crc_detects_transposed_bytes);
    RUN_TEST(test_crc_detects_a_single_flipped_bit);

    RUN_TEST(test_decodes_a_single_symbol);
    RUN_TEST(test_decodes_a_whole_captured_message);
    RUN_TEST(test_ninth_bit_marks_a_message_start);
    RUN_TEST(test_merged_runs_decode_the_same);
    RUN_TEST(test_inverted_wiring_decodes_the_same);
    RUN_TEST(test_tolerates_skewed_bit_timing);
    RUN_TEST(test_idle_completes_a_symbol_ending_in_ones);
    RUN_TEST(test_stop_bit_low_is_a_framing_error);
    RUN_TEST(test_resynchronises_after_a_framing_error);
    RUN_TEST(test_idle_high_alone_emits_nothing);
    RUN_TEST(test_reset_drops_a_partial_symbol);

    RUN_TEST(test_never_disarms_an_already_disarmed_panel);
    RUN_TEST(test_disarms_an_armed_panel);
    RUN_TEST(test_does_not_disarm_without_a_code);
    RUN_TEST(test_arms_away_when_ready);
    RUN_TEST(test_arms_stay_when_ready);
    RUN_TEST(test_r128_stay_never_falls_back_to_the_legacy_button);
    RUN_TEST(test_r128_stay_path_keeps_away_and_pin_disarm);
    RUN_TEST(test_r128_stay_frame_matches_the_touchnav_partial_capture);
    RUN_TEST(test_r128_stay_result_waits_for_the_final_panel_state);
    RUN_TEST(test_does_not_arm_when_not_ready);
    RUN_TEST(test_disarms_even_when_not_ready);
    RUN_TEST(test_ready_gate_on_disarm_can_be_restored);
    RUN_TEST(test_nothing_to_do_when_already_in_the_requested_state);
    RUN_TEST(test_does_not_resend_an_acknowledged_target);
    RUN_TEST(test_gives_up_after_the_retry_limit);
    RUN_TEST(test_retries_below_the_limit);
    RUN_TEST(test_clears_a_target_the_panel_has_already_reached);
    RUN_TEST(test_does_not_switch_between_armed_modes);

    RUN_TEST(test_disarmed_and_ready);
    RUN_TEST(test_armed_away);
    RUN_TEST(test_armed_stay);
    RUN_TEST(test_alarm_wins_over_armed_state);
    RUN_TEST(test_entry_delay_reports_pending);
    RUN_TEST(test_exit_delay_reports_arming);
    RUN_TEST(test_transition_flags_clear_stable);
    RUN_TEST(test_zone_bitmap_first_byte);
    RUN_TEST(test_zone_bitmap_respects_the_zone_count);
    RUN_TEST(test_ha_state_names_are_the_ones_home_assistant_expects);

    RUN_TEST(test_address_indexing);
    RUN_TEST(test_untouched_bus_is_all_free);
    RUN_TEST(test_answering_keypad_is_taken);
    RUN_TEST(test_silent_keypad_is_orphaned_not_free);
    RUN_TEST(test_one_poll_is_not_enough_to_claim_occupancy);
    RUN_TEST(test_picks_the_first_gap);
    RUN_TEST(test_keeps_an_address_that_is_still_ours);
    RUN_TEST(test_reclaims_our_own_orphaned_address);
    RUN_TEST(test_does_not_steal_someone_elses_orphaned_address);
    RUN_TEST(test_moves_when_our_address_was_taken_over);
    RUN_TEST(test_reports_no_address_when_the_bus_is_full);
    RUN_TEST(test_reply_credits_only_the_most_recent_poll);
    RUN_TEST(test_no_resurvey_just_after_boot);
    RUN_TEST(test_resurvey_once_we_have_been_quiet_long_enough);
    RUN_TEST(test_no_resurvey_when_the_bus_is_silent);
    RUN_TEST(test_no_resurvey_when_no_other_keypad_is_polled);
    RUN_TEST(test_no_resurvey_while_still_being_polled);
    RUN_TEST(test_no_resurvey_twice_in_quick_succession);

    RUN_TEST(test_short_form_header_is_two_bytes);
    RUN_TEST(test_long_form_header_is_three_bytes);
    RUN_TEST(test_base_type_strips_the_flag);
    RUN_TEST(test_ordinary_messages_are_printed_whole);
    RUN_TEST(test_pin_echo_payload_is_hidden_entirely);
    RUN_TEST(test_long_form_code_bytes_are_hidden_but_the_function_is_not);
    RUN_TEST(test_short_form_code_bytes_shift_with_the_header);
    RUN_TEST(test_no_code_byte_is_ever_left_visible);
    RUN_TEST(test_location_data_is_hidden_but_its_identity_is_not);
    RUN_TEST(test_a_read_request_is_printed_whole);
    RUN_TEST(test_r128_history_reads_the_advertised_index);
    RUN_TEST(test_r128_history_decodes_touchnav_entries);
    RUN_TEST(test_r128_history_rejects_invalid_entries);
    RUN_TEST(test_r128_history_payload_is_hidden_in_traces);
    RUN_TEST(test_the_program_code_in_a_location_window_is_hidden);

    RUN_TEST(test_parses_a_feature_selection_location);
    RUN_TEST(test_parses_a_numeric_location);
    RUN_TEST(test_rejects_a_truncated_reply);
    RUN_TEST(test_builds_the_captured_read_request);
    RUN_TEST(test_builds_the_captured_write);
    RUN_TEST(test_a_write_preserves_the_spillover_tail);
    RUN_TEST(test_refuses_to_edit_the_neighbours);
    RUN_TEST(test_segment_bounds_follow_the_location);
    RUN_TEST(test_an_unedited_round_trip_is_byte_identical);
    RUN_TEST(test_the_program_code_locations_are_locked);
    RUN_TEST(test_ordinary_locations_are_not_locked);
    RUN_TEST(test_the_reliance_locks_its_own_program_code);
    RUN_TEST(test_r128_table_matches_what_the_panel_reported);
    RUN_TEST(test_r128_zone_types_by_name);
    RUN_TEST(test_r128_shared_bit_names);
    RUN_TEST(test_r128_names_parse);
    RUN_TEST(test_the_master_user_slot_is_locked);
    RUN_TEST(test_ordinary_user_slots_are_not_locked);
    RUN_TEST(test_parse_records_how_much_was_fetched);
    RUN_TEST(test_a_long_location_declares_more_than_one_window);
    RUN_TEST(test_set_segment_still_refuses_past_the_window);

    RUN_TEST(test_table_matches_what_the_panel_reported);
    RUN_TEST(test_known_nx6v2_locations);
    RUN_TEST(test_the_two_panels_disagree);
    RUN_TEST(test_all_panels_have_tables);
    RUN_TEST(test_the_original_family_panels_differ);
    RUN_TEST(test_the_v2_panels_share_one_map);
    RUN_TEST(test_every_panel_name_round_trips);
    RUN_TEST(test_every_entry_is_plausible);
    RUN_TEST(test_table_is_sorted_and_unique);
    RUN_TEST(test_unknown_locations_return_null);
    RUN_TEST(test_model_names_round_trip);
    RUN_TEST(test_bit_names_match_the_manual);
    RUN_TEST(test_expander_trouble_bit_is_documented);
    RUN_TEST(test_both_panels_have_bit_text);
    RUN_TEST(test_undocumented_bits_return_null);
    RUN_TEST(test_entry_and_exit_time_ranges);
    RUN_TEST(test_siren_time_range_is_not_the_default);
    RUN_TEST(test_bit_settings_resolve_to_the_right_bit);
    RUN_TEST(test_setting_names_are_unique_and_findable);
    RUN_TEST(test_lookup_is_case_insensitive_and_safe);
    RUN_TEST(test_every_documented_location_has_a_setting);
    RUN_TEST(test_every_setting_fits_its_location);
    RUN_TEST(test_zone_type_bits_apply_across_the_whole_range);
    RUN_TEST(test_pattern_described_ranges_are_present);
    RUN_TEST(test_multi_column_bit_tables_are_read);

    RUN_TEST(test_disarm_during_exit_delay_is_actually_sent);
    RUN_TEST(test_disarm_during_entry_delay_is_actually_sent);
    RUN_TEST(test_stable_panel_matching_the_target_still_does_nothing);
    RUN_TEST(test_mid_transition_never_disarms_a_disarmed_panel);
    RUN_TEST(test_mid_transition_does_not_undo_a_keypad_action);
    RUN_TEST(test_mid_transition_still_respects_the_retry_limit);

    RUN_TEST(test_idle_flushes_against_the_idle_level);
    RUN_TEST(test_idle_with_nothing_in_flight_emits_nothing);
    RUN_TEST(test_idle_is_polarity_independent);

    return UNITY_END();
}
