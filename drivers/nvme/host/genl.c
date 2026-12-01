/*
 * genl.c
 *
 *  Created on: Nov 27, 2026
 *      Author: nilay
 */

#include <linux/skbuff.h>
#include <net/genetlink.h>

#include "nvme.h"

#define NVME_GENL_FAMILY_NAME		"nvme"
#define NVME_GENL_VERSION		0x1
#define NVME_GENL_MCAST_GROUP_NAME	"nvme_mc_group"

__attribute__((optimize("O0")))
static int nvme_genl_get_ctrl_state(struct sk_buff *skb, struct genl_info *info);

/* attributes */
enum {
	NVME_GENL_ATTR_UNSPEC,
	NVME_GENL_ATTR_CTRL_NAME,
	NVME_GENL_ATTR_CTRL_STATE,
	__NVME_GENL_ATTR_MAX,
};

#define NVME_GENL_ATTR_MAX	(__NVME_GENL_ATTR_MAX - 1)

/* commands */
enum {
	NVME_GENL_CMD_UNSEPC,
	NVME_GENL_CMD_GET_CTRL_STATE,
	NVME_GENL_CMD_MCAST_CTRL_STATE,
	__NVME_GENL_CMD_MAX,
};

#define NVME_GENL_CMD_MAX	(__NVME_GENL_CMD_MAX - 1)

static const struct nla_policy nvme_genl_attr_policy[NVME_GENL_ATTR_MAX + 1] = {
	[NVME_GENL_ATTR_CTRL_NAME] 	= { .type = NLA_STRING },
	[NVME_GENL_ATTR_CTRL_STATE]	= { .type = NLA_STRING },
};

static struct genl_ops nvme_genl_ops[] = {
	{
		.cmd = NVME_GENL_CMD_GET_CTRL_STATE,
		.policy = nvme_genl_attr_policy,
		.doit = nvme_genl_get_ctrl_state,
	},
};

static const struct genl_multicast_group nvme_genl_multicast_group[] = {
	{ .name = NVME_GENL_MCAST_GROUP_NAME },
};

static struct genl_family nvme_genl_family __ro_after_init = {
	.name 		= NVME_GENL_FAMILY_NAME,
	.version 	= NVME_GENL_VERSION,
	.maxattr 	= NVME_GENL_ATTR_MAX,
	.ops 		= nvme_genl_ops,
	.n_ops 		= ARRAY_SIZE(nvme_genl_ops),
	.mcgrps 	= nvme_genl_multicast_group,
	.n_mcgrps 	= ARRAY_SIZE(nvme_genl_multicast_group),
};
MODULE_ALIAS_GENL_FAMILY(NVME_GENL_FAMILY_NAME);

static const char *const state_name[] = {
	[NVME_CTRL_NEW]		= "new",
	[NVME_CTRL_LIVE]	= "live",
	[NVME_CTRL_RESETTING]	= "resetting",
	[NVME_CTRL_CONNECTING]	= "connecting",
	[NVME_CTRL_DELETING]	= "deleting",
	[NVME_CTRL_DELETING_NOIO]= "deleting (no IO)",
	[NVME_CTRL_DEAD]	= "dead",
};

int nvme_genl_get_ctrl_state(struct sk_buff *skb, struct genl_info *info)
{
	struct sk_buff *msg;
	struct nvme_ctrl *ctrl;
	unsigned int state;
	void *hdr;
	char *name;
	int ret;

	if (info->attrs[NVME_GENL_ATTR_CTRL_NAME]) {
		name = nla_data(info->attrs[NVME_GENL_ATTR_CTRL_NAME]);
		pr_info("nvme_genl_get_ctrl_state: %s\n", name);
	} else {
		pr_info("nvme_genl_get_ctrl_state: missing attribute NVME_GENL_ATTR_CTRL_NAME\n");
		return -EINVAL;
	}

	ctrl = __nvme_find_get_ctrl(name);
	if (!ctrl) {
		pr_info("nvme_genl_get_ctrl_state: can't find ctrl matching name %s\n", name);
		return -EINVAL;
	}

	state = nvme_ctrl_state(ctrl);
	nvme_put_ctrl(ctrl);
	if (state >= ARRAY_SIZE(state_name))
		return -EINVAL;

	/* allocate the buffer for reply */
	msg = nlmsg_new(NLMSG_DEFAULT_SIZE, GFP_KERNEL);
	if (!msg) {
		pr_err("nvme_genl_get_ctrl_state: failed to allocate memory\n");
		return -ENOMEM;
	}

	/* encode headers (nlmsghdr + genlmsghdr) */
	hdr = genlmsg_put_reply(msg, info, &nvme_genl_family, 0,
			NVME_GENL_CMD_GET_CTRL_STATE);
	if (!hdr) {
		pr_err("nvme_genl_get_ctrl_state: failed to encode headers\n");
		ret = -EMSGSIZE;
		goto out;
	}

	/* add the attribute */
	ret = nla_put_string(msg, NVME_GENL_ATTR_CTRL_STATE, state_name[state]);
	if (ret) {
		pr_err("nvme_genl_get_ctrl_state: failed to add attribute in reply\n");
		genlmsg_cancel(msg, hdr);
		goto out;
	}

	/* finalize the message and send it */
	genlmsg_end(msg, hdr);

	ret = genlmsg_reply(msg, info);
	if (ret) {
		pr_err("nvme_genl_get_ctrl_state: failed to send message\n");
		goto out_reply;
	}

	pr_info("nvme_genl_get_ctrl_state: data sent\n");

	return 0;
out:
	nlmsg_free(msg);
out_reply:
	return ret;
}

int nvme_genl_mcast_ctrl_state(struct nvme_ctrl *ctrl)
{
	struct sk_buff *skb;
	void *hdr;
	int ret;
	unsigned int state;

	state = nvme_ctrl_state(ctrl);
	if (state > ARRAY_SIZE(state_name))
		return -EINVAL;

	/* allocate the buffer for sending multicast message */
	skb = genlmsg_new(NLMSG_DEFAULT_SIZE, GFP_KERNEL);
	if (!skb) {
		pr_err("nvme_genl_mcast_ctrl_state: failed to allocate memory\n");
		return -ENOMEM;
	}

	/* encode headers (nlmsghdr + genlmsghdr) */
	hdr = genlmsg_put(skb, 0, 0, &nvme_genl_family, 0,
			NVME_GENL_CMD_MCAST_CTRL_STATE);
	if (!hdr) {
		pr_err("nvme_genl_mcast_ctrl_state: failed to encode headers\n");
		ret = -EMSGSIZE;
		goto out_genlmsg_put;
	}

	/* add ctrl name */
	ret = nla_put_string(skb, NVME_GENL_ATTR_CTRL_NAME,
			dev_name(ctrl->device));
	if (ret) {
		pr_err("nvme_genl_mcast_ctrl_state: failed to add attribute NVME_GENL_ATTR_CTRL_NAME\n");
		goto out_nla_put;
	}

	/* add ctrl state */
	ret = nla_put_string(skb, NVME_GENL_ATTR_CTRL_STATE, state_name[state]);
	if (ret) {
		pr_err("nvme_genl_mcast_ctrl_state: failed to add attribute NVME_GENL_ATTR_CTRL_STATE\n");
		goto out_nla_put;
	}

	/* finalize message and send it */
	genlmsg_end(skb, hdr);

	ret = genlmsg_multicast(&nvme_genl_family, skb, 0, 0, GFP_KERNEL);
	if (ret) {
		pr_err("nvme_genl_mcast_ctrl_state: failed to send message\n");
		goto out_genlmsg_multicast;
	}

	pr_info("nvme_genl_mcast_ctrl_state: data sent\n");

	return 0;

out_nla_put:
	genlmsg_cancel(skb, hdr);
out_genlmsg_put:
	nlmsg_free(skb);
out_genlmsg_multicast:
	return ret;
}

int nvme_genl_register_family(void)
{
	int ret;

	ret = genl_register_family(&nvme_genl_family);
	if (ret)
		pr_err("Failed to register nvme generic netlink family\n");

	return ret;
}

void nvme_genl_unregister_family(void)
{
	genl_unregister_family(&nvme_genl_family);
}
