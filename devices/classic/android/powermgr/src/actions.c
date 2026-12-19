/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/actions.h>

#include <string.h>

void q20pm_actions_init(struct q20pm_actions *actions,
			const struct q20pm_action_ops *ops, uint32_t *deadline)
{
	memset(actions, 0, sizeof(*actions));
	actions->ops = ops;
	actions->deadline = deadline;
	/* rpm_lpr_init 0x19860: first selector 0xfffefcff, the rest all ones. */
	actions->selector[0] = 0xfffefcff;
	actions->selector[1] = 0xffffffff;
	actions->selector[2] = 0xffffffff;
}

static void put_pair(struct q20pm_actions *a, uint32_t resource,
		     uint32_t first, uint32_t second)
{
	uint32_t data[2];

	data[0] = first;
	data[1] = second;
	a->ops->rpmsleep_put_sleep(resource, sizeof(data), data);
}

void q20pm_afab_min_enter(struct q20pm_actions *a)
{
	uint32_t zero = 0;

	a->ops->rpmsleep_put_sleep(8, sizeof(zero), &zero);
	a->ops->rpmsleep_put_sleep(16, sizeof(zero), &zero);
}

void q20pm_afab_min_exit(struct q20pm_actions *a)
{
	(void)a;
}

void q20pm_afab_nom_enter(struct q20pm_actions *a)
{
	uint32_t value = 200000;

	a->ops->rpmsleep_put_sleep(8, sizeof(value), &value);
	a->ops->rpmsleep_put_sleep(16, sizeof(value), &value);
}

void q20pm_afab_nom_exit(struct q20pm_actions *a)
{
	(void)a;
}

void q20pm_l2_no_retention_enter(struct q20pm_actions *a)
{
	a->ops->spm_set_low_power_mode(9, 2);
	a->ops->spm_enable(2, 1);
}

void q20pm_l2_no_retention_exit(struct q20pm_actions *a)
{
	a->ops->spm_enable(2, 0);
}

void q20pm_l2_gdhs_enter(struct q20pm_actions *a)
{
	a->ops->spm_set_low_power_mode(8, 2);
	a->ops->spm_enable(2, 1);
}

void q20pm_l2_gdhs_exit(struct q20pm_actions *a)
{
	a->ops->spm_enable(2, 0);
}

void q20pm_l2_retention_enter(struct q20pm_actions *a)
{
	a->ops->spm_set_low_power_mode(7, 2);
	a->ops->spm_set_rpm_bypass(0, 2);
	a->ops->spm_enable(2, 1);
}

void q20pm_l2_retention_exit(struct q20pm_actions *a)
{
	a->ops->spm_enable(2, 0);
}

void q20pm_spm_core0_handshake_enter(struct q20pm_actions *a,
				    q20pm_tick_t duration)
{
	a->deadline[0] = a->ops->timetick() + duration;
}

void q20pm_spm_core0_handshake_exit(struct q20pm_actions *a)
{
	(void)a;
}

void q20pm_spm_core1_handshake_enter(struct q20pm_actions *a,
				    q20pm_tick_t duration)
{
	a->deadline[1] = a->ops->timetick() + duration;
}

void q20pm_spm_core1_handshake_exit(struct q20pm_actions *a)
{
	(void)a;
}

void q20pm_rpm_handshake_enter(struct q20pm_actions *a)
{
	q20pm_tick_t start;
	q20pm_tick_t now;
	uint32_t first;
	uint32_t second;
	uint32_t remaining0;
	uint32_t remaining1;
	int pick;
	q20pm_tick_t after;

	a->ops->rpmsleep_begin();
	a->ops->rpmsleep_put_sleep(1, sizeof(a->selector), a->selector);
	start = a->ops->timetick();
	first = a->deadline[0];
	second = a->deadline[1];
	remaining0 = first - start;
	now = a->ops->timetick();
	remaining1 = second - now;
	pick = remaining1 < remaining0;
	after = a->ops->timetick();
	a->ops->rpmsleep_set_timed_trigger((pick ? second : first) - after);
}

void q20pm_rpm_batch_send_handshake_enter(struct q20pm_actions *a)
{
	uint32_t zero = 0;

	(void)a->deadline;
	a->ops->rpmsleep_put_sleep(9, sizeof(zero), &zero);
	a->ops->rpmsleep_end();
}

void q20pm_swfi0_clk_gate_enter(struct q20pm_actions *a)
{
	a->ops->spm_set_low_power_mode(0, 0);
	a->ops->spm_enable(0, 1);
	a->ops->apps_shutdown(1, 1);
}

void q20pm_swfi0_clk_gate_exit(struct q20pm_actions *a)
{
	a->ops->spm_enable(0, 0);
}

void q20pm_swfi0_power_collapse_enter(struct q20pm_actions *a)
{
	a->ops->apps_shutdown(2, 1);
}

void q20pm_swfi0_l2cache_power_collapse_enter(struct q20pm_actions *a)
{
	uint32_t mode;

	a->l2_count++;
	if (a->l2_count == 2)
		mode = a->l2_flag != 0 ? 7 : 3;
	else
		mode = 1;
	a->ops->apps_shutdown(2, mode);
}

void q20pm_swfi0_l2cache_power_collapse_exit(struct q20pm_actions *a)
{
	if (a->l2_count > 0)
		a->l2_count--;
}

void q20pm_swfi1_clk_gate_enter(struct q20pm_actions *a)
{
	a->ops->spm_set_low_power_mode(0, 1);
	a->ops->spm_enable(1, 1);
	a->ops->apps_shutdown(1, 1);
}

void q20pm_swfi1_clk_gate_exit(struct q20pm_actions *a)
{
	a->ops->spm_enable(1, 0);
}

void q20pm_swfi1_power_collapse_enter(struct q20pm_actions *a)
{
	a->ops->apps_shutdown(2, 1);
}

void q20pm_swfi1_l2cache_power_collapse_enter(struct q20pm_actions *a)
{
	uint32_t first;
	uint32_t second;

	a->l2_count++;
	if (a->l2_count == 2) {
		first = 2;
		second = 3;
	} else {
		first = 2;
		second = 1;
	}
	a->ops->apps_shutdown(first, second);
}

void q20pm_swfi1_l2cache_power_collapse_exit(struct q20pm_actions *a)
{
	if (a->l2_count > 0)
		a->l2_count--;
}

void q20pm_vdd_dig_min_enter(struct q20pm_actions *a)
{
	put_pair(a, 61, 0x008b71b0, 0x00000401);
	put_pair(a, 32, 0x0088339c, 0x04800401);
	put_pair(a, 30, 0x0092b128, 0x069323e8);
	a->ops->tsens_disable();
}

void q20pm_vdd_dig_min_exit(struct q20pm_actions *a)
{
	a->ops->tsens_enable();
}

void q20pm_vdd_dig_svs_min_enter(struct q20pm_actions *a)
{
	put_pair(a, 61, 0x008e7ef0, 0x00000401);
	put_pair(a, 32, 0x008e7ef0, 0x04800401);
}

void q20pm_vdd_dig_svs_min_exit(struct q20pm_actions *a)
{
	(void)a;
}
