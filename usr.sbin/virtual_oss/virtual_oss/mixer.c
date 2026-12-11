/* GhostBSD: this file is a GhostBSD addition. */
/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * A mixer device with one "vol" control for everything virtual_oss plays,
 * so mixer(8) and sound servers can set the volume of a virtual device.
 */

#include <sys/types.h>
#include <sys/queue.h>
#include <sys/soundcard.h>

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <cuse.h>

#include "int.h"

#define	VMIXER_VOLUME_MAX	100

char voss_mixer_device[VMAX_STRING];

/* Written and read under atomic_lock(). */
static int vmixer_left = VMIXER_VOLUME_MAX;
static int vmixer_right = VMIXER_VOLUME_MAX;
static int vmixer_muted;

static int
vmixer_open(struct cuse_dev *pdev __unused, int fflags __unused)
{
	return (0);
}

static int
vmixer_close(struct cuse_dev *pdev __unused, int fflags __unused)
{
	return (0);
}

static int
vmixer_clamp(int volume)
{
	if (volume > VMIXER_VOLUME_MAX)
		return (VMIXER_VOLUME_MAX);
	return (volume);
}

static int
vmixer_ioctl(struct cuse_dev *pdev __unused, int fflags __unused,
    unsigned long cmd, void *peer_data)
{
	union {
		int	val;
		oss_mixerinfo mixer_info;
		mixer_info legacy_info;
	} data;
	int length;
	int error;
	int requested_mixer;

	length = IOCPARM_LEN(cmd);
	if (length < 0 || length > (int)sizeof(data))
		return (CUSE_ERR_INVALID);

	if (cmd & IOC_IN) {
		error = cuse_copy_in(peer_data, &data, length);
		if (error)
			return (error);
	}
	error = 0;

	atomic_lock();
	switch (cmd) {
	case SOUND_MIXER_READ_DEVMASK:
	case SOUND_MIXER_READ_STEREODEVS:
		data.val = SOUND_MASK_VOLUME;
		break;
	case SOUND_MIXER_READ_RECMASK:
	case SOUND_MIXER_READ_RECSRC:
	case SOUND_MIXER_READ_CAPS:
		data.val = 0;
		break;
	case SOUND_MIXER_READ_MUTE:
		data.val = vmixer_muted ? SOUND_MASK_VOLUME : 0;
		break;
	case SOUND_MIXER_WRITE_MUTE:
		vmixer_muted = (data.val & SOUND_MASK_VOLUME) != 0;
		break;
	case SOUND_MIXER_WRITE_VOLUME:
		vmixer_left = vmixer_clamp(data.val & 0xff);
		vmixer_right = vmixer_clamp((data.val >> 8) & 0xff);
		/* The caller reads back the volume it set. */
		/* FALLTHROUGH */
	case SOUND_MIXER_READ_VOLUME:
		data.val = vmixer_left | (vmixer_right << 8);
		break;
	case SNDCTL_MIXERINFO:
		/* The caller gets back the mixer number it asked for. */
		requested_mixer = data.mixer_info.dev;
		memset(&data.mixer_info, 0, sizeof(data.mixer_info));
		data.mixer_info.dev = requested_mixer;
		strlcpy(data.mixer_info.name, voss_mixer_device,
		    sizeof(data.mixer_info.name));
		strlcpy(data.mixer_info.id, voss_mixer_device,
		    sizeof(data.mixer_info.id));
		data.mixer_info.card_number = -1;
		data.mixer_info.legacy_device = -1;
		data.mixer_info.enabled = 1;
		snprintf(data.mixer_info.devnode,
		    sizeof(data.mixer_info.devnode), "/dev/%s",
		    voss_mixer_device);
		break;
	case SOUND_MIXER_INFO:
		memset(&data.legacy_info, 0, sizeof(data.legacy_info));
		strlcpy(data.legacy_info.name, voss_mixer_device,
		    sizeof(data.legacy_info.name));
		strlcpy(data.legacy_info.id, voss_mixer_device,
		    sizeof(data.legacy_info.id));
		break;
	default:
		error = CUSE_ERR_INVALID;
		break;
	}
	atomic_unlock();

	if (error == 0 && (cmd & IOC_OUT))
		error = cuse_copy_out(&data, peer_data, length);
	return (error);
}

const struct cuse_methods vmixer_methods = {
	.cm_open = vmixer_open,
	.cm_close = vmixer_close,
	.cm_ioctl = vmixer_ioctl,
};

/* Scale the mixed output, interleaved left and right, by the volume. */
/* cuse turns the same characters into '_' when it creates the device. */
void
vmixer_set_name(const char *name)
{
	char *character;

	strlcpy(voss_mixer_device, name, sizeof(voss_mixer_device));
	for (character = voss_mixer_device; *character != 0; character++) {
		if (isalnum((unsigned char)*character) || *character == '.' ||
		    *character == '_' || *character == '/')
			continue;
		*character = '_';
	}
}

void
vmixer_apply(int64_t *buffer, int channels, int samples)
{
	int64_t volume;
	int channel;
	int sample;

	if (!vmixer_muted && vmixer_left == VMIXER_VOLUME_MAX &&
	    vmixer_right == VMIXER_VOLUME_MAX)
		return;

	for (sample = 0; sample != samples; sample++) {
		for (channel = 0; channel != channels; channel++) {
			if (vmixer_muted)
				volume = 0;
			else if (channel & 1)
				volume = vmixer_right;
			else
				volume = vmixer_left;
			buffer[sample * channels + channel] =
			    buffer[sample * channels + channel] * volume /
			    VMIXER_VOLUME_MAX;
		}
	}
}
