// Source: original for the youtubemusic addon (no upstream counterpart).
#include "ytmi18n.h"

#include <string.h>

#include "src/system/core/lang.h"

// English fallbacks for every string the addon passes through tr(). The player
// translations win when the rootfs language file has the key; the fork's new
// ytm_* keys are not in the player's files, so they are answered here.
static const struct {
	const char *key;
	const char *text;
} FALLBACKS[] = {
	{"added_to_favourites", "Added to favourites"},
	{"downloading", "Downloading..."},
	{"loading", "Loading..."},
	{"searching", "Searching..."},
	{"signed_in", "Signed in"},
	{"signed_out", "Signed out"},
	{"start_mix", "Start Mix"},
	{"ytm_liked_songs", "Liked songs"},
	{"ytm_search_ytm", "Search YouTube Music"},
	{"ytm_settings", "YouTube Music settings"},
	{"ytm_sign_out_of_ytm", "Sign out of YouTube Music"},
	{"ytm_most_streamed", "Top songs"},
	{"ytm_recommended_for_you", "Recommended for you"},
	{"ytm_opus_160", "Opus 160 kbps"},
	{"ytm_aac_128", "AAC 128 kbps"},
	{"delete_the_playlist", "Delete the playlist?"},
	{"new_releases", "New releases"},
	{"remove_from_favourites_2", "Remove from favourites?"},
	{"sign_in", "Sign in"},
	{"wi_fi_settings", "Wi-Fi settings"},
	{"albums", "Albums"},
	{"api_keys_unavailable", "YouTube Music is unavailable"},
	{"artist_album_or_track", "Artist, album or track"},
	{"artists", "Artists"},
	{"audio_quality", "Audio quality"},
	{"cache_folder_failed", "Cannot create the cache folder"},
	{"cannot_start_the_download", "Cannot start the download"},
	{"cannot_start_the_request", "Cannot start the request"},
	{"card_full", "The card is full"},
	{"card_write_failed", "Cannot write to the card"},
	{"download_cancelled", "Download cancelled"},
	{"download_failed", "Download failed"},
	{"download_interrupted", "Download interrupted"},
	{"download_no_card", "No card to download onto"},
	{"enable_wi_fi_first", "Enable Wi-Fi first"},
	{"favourite_albums", "Favourite albums"},
	{"favourite_tracks", "Favourite tracks"},
	{"my_playlists", "My playlists"},
	{"no_results", "No results."},
	{"not_included", "not included"},
	{"out_of_memory", "Out of memory"},
	{"playlists", "Playlists"},
	{"search_tracks_2", "Tracks"},
	{"sign_out_confirm_note", "Sign out of %s?"},
	{"stream_not_in_subscription", "This track is not included in your subscription"},
	{"stream_slow_connection", "Slow connection: the track starts in about %d s"},
	{"will_no_longer_be_one_of", "\"%s\" will no longer be one of your favourite tracks."},
	{"will_no_longer_be_one_of_2", "\"%s\" will no longer be one of your favourite albums."},
	{"ytm", "YouTube Music"},
	{"ytm_album_without_id", "This album has no identifier"},
	{"ytm_answered_with", "YouTube Music answered with HTTP %d"},
	{"ytm_ask_for_a_new_code", "Ask for a new code"},
	{"ytm_asking_code", "Asking YouTube Music for a code..."},
	{"ytm_cannot_reach_ytm", "Could not reach YouTube Music"},
	{"ytm_change_refused", "YouTube Music refused the change"},
	{"ytm_delete_playlist_confirm_note", "Delete the playlist \"%s\"?"},
	{"ytm_format_unsupported", "This audio format is not supported"},
	{"ytm_login_address_note", "Open this address on a phone or computer and enter the code below."},
	{"ytm_login_privacy_note", "The code only grants access to your YouTube Music library. You can sign out at any time."},
	{"ytm_login_qr_note", "Scan the code with a phone, or open the address below and enter the code."},
	{"ytm_empty_range", "YouTube Music returned an empty audio range"},
	{"ytm_manifest_incomplete", "YouTube Music returned an incomplete stream"},
	{"ytm_mix_failed", "Could not start the mix"},
	{"ytm_refused_playback", "YouTube refused playback (bot check)"},
	{"ytm_no_oauth_keys", "Sign-in needs an OAuth client id and secret in settings.ini"},
	{"ytm_no_track_address", "YouTube Music did not return a playable stream"},
	{"ytm_not_signed_in", "Not signed in to YouTube Music"},
	{"ytm_not_supported", "Not supported by YouTube Music"},
	{"ytm_playlist_without_id", "This playlist has no identifier"},
	{"ytm_sign_in_failed", "Sign-in failed"},
	{"ytm_sign_in_to_ytm", "Sign in to YouTube Music"},
	{"ytm_the_code_has_expired", "The code has expired"},
	{"ytm_track_without_id", "This track has no identifier"},
	{"ytm_unreadable_reply", "YouTube Music sent an unreadable reply"},
};

const char *ytm_tr(const char *key) {
	if (!key) {
		return "";
	}
	const char *translated = tr(key);
	if (translated && strcmp(translated, key) != 0 && translated[0]) {
		return translated;
	}
	for (size_t i = 0; i < sizeof(FALLBACKS) / sizeof(FALLBACKS[0]); i++) {
		if (strcmp(FALLBACKS[i].key, key) == 0) {
			return FALLBACKS[i].text;
		}
	}
	return key; // already an English sentence, or a key without a translation
}
