/*
 * Wolfenstein: Enemy Territory GPL Source Code
 * Copyright (C) 1999-2010 id Software LLC, a ZeniMax Media company.
 *
 * ET: Legacy
 * Copyright (C) 2012-2024 ET:Legacy team <mail@etlegacy.com>
 *
 * This file is part of ET: Legacy - http://www.etlegacy.com
 *
 * ET: Legacy is free software: you can redistribute it
 * and/or modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation, either version 3 of the License,
 * or (at your option) any later version.
 *
 * ET: Legacy is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with ET: Legacy. If not, see <http://www.gnu.org/licenses/>.
 */
/**
 * @file g_endstats.c
 * @brief End of round awards and kill/death statistics versus every opponent.
 *
 * Native port of endstats.lua by x0rnn (most kill assists, killsteals, headshot
 * kills, highest light weapon accuracy, most dynamites planted, ...).
 *
 * Cvars: g_endstats, g_endstatsVs, g_endstatsLog, g_endstatsDelay
 */

#include "g_local.h"

#define ES_HITBUF           16      ///< remembered recent hits per victim
#define ES_ASSIST_WINDOW    1500    ///< ms a hit counts for assists / killsteals
#define ES_NUM_AWARDS       46
#define ES_MAX_ROWS         96
#define ES_COLS             3
#define ES_CELL             128

typedef struct
{
	int attacker;                   ///< -1 = empty slot
	int damage;
	int mod;
	int time;
} es_hit_t;

typedef struct
{
	// counters (what the Lua script kept in topshots[i][n])
	int lwKills;                    ///< [1]  light weapon kills
	int pistolKills;                ///< [2]
	int rifleKills;                 ///< [3]
	int rifleNadeKills;             ///< [4]
	int sniperKills;                ///< [5]
	int knifeKills;                 ///< [6]
	int airKills;                   ///< [7]
	int mineKills;                  ///< [8]
	int grenadeKills;               ///< [9]
	int panzerKills;                ///< [10]
	int mortarKills;                ///< [11]
	int panzerDeaths;               ///< [12]
	int mortarDeaths;               ///< [13]
	int mkBest;                     ///< [14] most light weapon kills inside one multikill window
	int mkBestTime;                 ///< [15] ms that multikill took
	float rifleNadeFar;             ///< [16] farthest riflenade kill (m)
	int multiKills;                 ///< [17]
	int mg42Kills;                  ///< [18]
	int mg42Deaths;                 ///< [19]
	int revives;                    ///< [20]
	int revived;                    ///< [21]
	int dynPlanted;                 ///< [22]
	int dynDefused;                 ///< [23]
	int doubleKills;                ///< [24] (includes multikills, see ES_Awards)
	int bestKillSpree;              ///< [25]
	int bestDeathSpree;             ///< [26]
	int objStolen;                  ///< [27]
	int objReturned;                ///< [28]
	int assists;                    ///< [29]
	int killsteals;                 ///< [30]
	int hsKills;                    ///< [31]
	int usefulKills;                ///< [34]

	// running state
	int killSpree;
	int deathSpree;
	int kmTime;
	int kmCount;
	int mkCount;
	int mkStart;
	int mkEnd;

	int kills;
	int deaths;
	int vs[MAX_CLIENTS];            ///< kills this client made against client n

	int deathTime;
	int deathTotal;

	es_hit_t hits[ES_HITBUF];
	int hitHead;
} es_client_t;

typedef struct
{
	char c[ES_COLS][ES_CELL];
} es_row_t;

static es_client_t es[MAX_CLIENTS];
static qboolean    es_shown = qfalse;
static es_row_t    es_rows[ES_MAX_ROWS];

static const char *es_names[ES_NUM_AWARDS + 1] =
{
	"",
	"Most damage given", "Most damage received", "Most team damage given", "Most team damage received",
	"Most teamkills", "Most selfkills", "Most deaths", "Most kills per minute",
	"Quickest multikill w/ light weapons", "",
	"Farthest riflenade kill", "Most light weapon kills", "Most pistol kills", "Most rifle kills",
	"Most riflenade kills", "Most sniper kills", "Most knife kills", "Most air support kills",
	"Most mine kills", "Most grenade kills", "Most panzer kills", "Most mortar kills",
	"Most panzer deaths", "Mortarmagnet", "Most multikills", "Most MG42 kills",
	"Most MG42 deaths", "Most revives", "Most revived", "Best K/D ratio",
	"Most dynamites planted", "Most dynamites defused", "Most doublekills", "Longest killing spree",
	"Longest death spree", "Most objectives stolen", "Most objectives returned", "Most corpse gibs",
	"Most kill assists", "Most killsteals", "Most headshot kills", "Most damage per minute",
	"Tank/Meatshield (Refuses to die)", "Most useful kills (>Half respawn time left)",
	"Full respawn king", "Least time dead (What spawn?)"
};

/*
 * MOD classification (same sets as the Lua tables, using MOD_* names)
 */

/**
 * @brief Weapons whose hits are recorded for assists/killsteals (Lua: light_weapons)
 */
static qboolean ES_IsLightWeapon(int mod)
{
	switch (mod)
	{
	case MOD_MACHINEGUN:
	case MOD_BROWNING:
	case MOD_MG42:
	case MOD_KNIFE:
	case MOD_LUGER:
	case MOD_COLT:
	case MOD_MP40:
	case MOD_THOMPSON:
	case MOD_STEN:
	case MOD_GARAND:
	case MOD_SILENCER:
	case MOD_FG42:
	case MOD_FG42SCOPE:
	case MOD_FLAMETHROWER:
	case MOD_CARBINE:
	case MOD_KAR98:
	case MOD_MOBILE_MG42:
	case MOD_SILENCED_COLT:
	case MOD_GARAND_SCOPE:
	case MOD_K43:
	case MOD_K43_SCOPE:
	case MOD_AKIMBO_COLT:
	case MOD_AKIMBO_LUGER:
	case MOD_AKIMBO_SILENCEDCOLT:
	case MOD_AKIMBO_SILENCEDLUGER:
	case MOD_KNIFE_KABAR:
	case MOD_MOBILE_BROWNING:
	case MOD_MP34:
		return qtrue;
	default:
		return qfalse;
	}
}

/**
 * @brief ES_IsExplosive (Lua: explosives)
 */
static qboolean ES_IsExplosive(int mod)
{
	switch (mod)
	{
	case MOD_PANZERFAUST:
	case MOD_GRENADE_LAUNCHER:
	case MOD_GRENADE_PINEAPPLE:
	case MOD_MAPMORTAR:
	case MOD_MAPMORTAR_SPLASH:
	case MOD_DYNAMITE:
	case MOD_AIRSTRIKE:
	case MOD_ARTY:
	case MOD_GPG40:
	case MOD_M7:
	case MOD_LANDMINE:
	case MOD_SATCHEL:
	case MOD_MORTAR:
	case MOD_MORTAR2:
	case MOD_BAZOOKA:
		return qtrue;
	default:
		return qfalse;
	}
}

/**
 * @brief Pistols (also akimbo and silenced)
 */
static qboolean ES_IsPistol(int mod)
{
	switch (mod)
	{
	case MOD_LUGER:
	case MOD_COLT:
	case MOD_SILENCER:
	case MOD_SILENCED_COLT:
	case MOD_AKIMBO_COLT:
	case MOD_AKIMBO_LUGER:
	case MOD_AKIMBO_SILENCEDCOLT:
	case MOD_AKIMBO_SILENCEDLUGER:
		return qtrue;
	default:
		return qfalse;
	}
}

/**
 * @brief Pistols and SMGs: the weapons used for the "light weapon multikill"
 */
static qboolean ES_IsMultiKillWeapon(int mod)
{
	return (ES_IsPistol(mod) || mod == MOD_MP40 || mod == MOD_THOMPSON || mod == MOD_STEN || mod == MOD_MP34) ? qtrue : qfalse;
}

/*
 * helpers
 */

/**
 * @brief ES_Team
 */
static int ES_Team(int clientNum)
{
	return level.clients[clientNum].sess.sessionTeam;
}

/**
 * @brief ES_InPlay
 */
static qboolean ES_InPlay(int clientNum)
{
	gclient_t *cl;

	if (clientNum < 0 || clientNum >= MAX_CLIENTS)
	{
		return qfalse;
	}

	cl = &level.clients[clientNum];

	if (cl->pers.connected != CON_CONNECTED)
	{
		return qfalse;
	}

	return (cl->sess.sessionTeam == TEAM_AXIS || cl->sess.sessionTeam == TEAM_ALLIES) ? qtrue : qfalse;
}

/**
 * @brief ES_Active
 */
static qboolean ES_Active(void)
{
	return (g_endstats.integer && g_gamestate.integer == GS_PLAYING) ? qtrue : qfalse;
}

/**
 * @brief Time until the next reinforcement wave of the given team
 * @return ms until next wave, 0 if unknown
 * @note same formula the cgame uses for the reinforcement counter
 */
static int ES_ReinfRemaining(int team, int *deployTime)
{
	int deploy, offset;

	if (team == TEAM_AXIS)
	{
		deploy = g_redlimbotime.integer;
		offset = level.dwRedReinfOffset;
	}
	else
	{
		deploy = g_bluelimbotime.integer;
		offset = level.dwBlueReinfOffset;
	}

	*deployTime = deploy;

	if (deploy <= 0)
	{
		return 0;
	}

	return deploy - ((offset + level.time - level.startTime) % deploy);
}

/**
 * @brief ES_KillSpreeEnd
 */
static void ES_KillSpreeEnd(int id)
{
	if (es[id].killSpree >= 3 && es[id].killSpree > es[id].bestKillSpree)
	{
		es[id].bestKillSpree = es[id].killSpree;
	}
}

/**
 * @brief ES_DeathSpreeEnd
 */
static void ES_DeathSpreeEnd(int id)
{
	if (es[id].deathSpree >= 3 && es[id].deathSpree > es[id].bestDeathSpree)
	{
		es[id].bestDeathSpree = es[id].deathSpree;
	}
}

/**
 * @brief ES_CheckMultiKill
 */
static void ES_CheckMultiKill(int id, int mod)
{
	es_client_t *e   = &es[id];
	int         now  = level.time;

	if (now - e->kmTime < 3000)
	{
		e->kmCount++;

		if (ES_IsMultiKillWeapon(mod))
		{
			e->mkCount++;

			if (e->mkStart == 0)
			{
				e->mkStart = now;
			}
			else
			{
				e->mkEnd = now;
			}

			if (e->mkCount >= 3 && e->mkCount >= e->mkBest)
			{
				if (e->mkCount > e->mkBest)
				{
					e->mkBest     = e->mkCount;
					e->mkBestTime = e->mkEnd - e->mkStart;
				}
				else if ((e->mkEnd - e->mkStart) < e->mkBestTime)
				{
					e->mkBestTime = e->mkEnd - e->mkStart;
				}
			}
		}

		if (e->kmCount == 2)
		{
			e->doubleKills++;
		}
		else if (e->kmCount == 3 || e->kmCount == 6)
		{
			e->multiKills++;
		}
	}
	else
	{
		e->kmCount = 1;
		e->mkCount = 1;
		e->mkStart = 0;
		e->mkEnd   = 0;
	}

	e->kmTime = now;
}

/**
 * @brief Clear all of a client's stats (and what the others made against him)
 */
static void ES_ResetClient(int id)
{
	int j;

	Com_Memset(&es[id], 0, sizeof(es_client_t));

	for (j = 0; j < ES_HITBUF; j++)
	{
		es[id].hits[j].attacker = -1;
	}

	for (j = 0; j < MAX_CLIENTS; j++)
	{
		es[j].vs[id] = 0;
	}
}

/**
 * @brief ES_ClearHits
 */
static void ES_ClearHits(int id)
{
	int j;

	for (j = 0; j < ES_HITBUF; j++)
	{
		es[id].hits[j].attacker = -1;
	}
	es[id].hitHead = 0;
}

/*
 * game hooks
 */

/**
 * @brief G_Endstats_Init - call from G_InitGame
 */
void G_Endstats_Init(void)
{
	int i;

	Com_Memset(es, 0, sizeof(es));

	for (i = 0; i < MAX_CLIENTS; i++)
	{
		ES_ClearHits(i);
	}

	es_shown = qfalse;
}

/**
 * @brief Called from G_DamageExt right before the damage is applied (Lua: et_Damage)
 */
void G_Endstats_Damage(gentity_t *targ, gentity_t *attacker, int take, int mod, int hr, qboolean wasAlive)
{
	int         v = targ->s.number, a = attacker->s.number;
	es_client_t *e;
	es_hit_t    *h;

	if (!ES_Active() || !wasAlive || !targ->client || !attacker->client || v == a)
	{
		return;
	}

	if (v < 0 || v >= MAX_CLIENTS || a < 0 || a >= MAX_CLIENTS)
	{
		return;
	}

	if (!ES_IsLightWeapon(mod) && !ES_IsExplosive(mod))
	{
		return;
	}

	if (hr == HR_HEAD)
	{
		if (ES_IsExplosive(mod))
		{
			return;
		}

		if (ES_Team(v) != ES_Team(a) && take >= targ->health)
		{
			es[a].hsKills++;
		}
	}

	e = &es[v];
	h = &e->hits[e->hitHead];

	h->attacker = a;
	h->damage   = take;
	h->mod      = mod;
	h->time     = level.time;

	e->hitHead = (e->hitHead + 1) % ES_HITBUF;
}

/**
 * @brief Kill assists and killsteals
 */
static void ES_Assists(int victim, int killer, int mod, int vTeam, int kTeam)
{
	int i, now = level.time;
	int killerDmg = 0;
	int assistDmg[MAX_CLIENTS];
	int lastWpn[MAX_CLIENTS];
	int lastTime[MAX_CLIENTS];

	for (i = 0; i < MAX_CLIENTS; i++)
	{
		assistDmg[i] = 0;
		lastWpn[i]   = -1;
		lastTime[i]  = -1;
	}

	for (i = 0; i < ES_HITBUF; i++)
	{
		es_hit_t *h = &es[victim].hits[i];

		if (h->attacker < 0 || h->attacker >= MAX_CLIENTS)
		{
			continue;
		}

		if (now - h->time > ES_ASSIST_WINDOW || h->time > now)
		{
			continue;
		}

		if (h->attacker == killer)
		{
			killerDmg += h->damage;
		}
		else
		{
			assistDmg[h->attacker] += h->damage;

			if (h->time >= lastTime[h->attacker])
			{
				lastTime[h->attacker] = h->time;
				lastWpn[h->attacker]  = h->mod;
			}
		}
	}

	for (i = 0; i < MAX_CLIENTS; i++)
	{
		int aTeam;

		if (assistDmg[i] <= 0 || level.clients[i].pers.connected != CON_CONNECTED)
		{
			continue;
		}

		aTeam = ES_Team(i);

		if (vTeam != aTeam)
		{
			es[i].assists++;
		}

		if (assistDmg[i] > killerDmg && kTeam >= 0)
		{
			if (!ES_IsExplosive(mod) && !ES_IsExplosive(lastWpn[i]))
			{
				if (vTeam != aTeam && vTeam != kTeam)
				{
					es[killer].killsteals++;
				}
			}
		}
	}
}

/**
 * @brief Called from player_die (Lua: et_Obituary)
 * @param[in] victim client number
 * @param[in] killer client number or ENTITYNUM_WORLD
 * @param[in] mod meansOfDeath
 */
void G_Endstats_Obituary(int victim, int killer, int mod)
{
	int      vTeam, kTeam = -1;
	int      now = level.time;
	qboolean killerIsClient;

	if (!ES_Active() || victim < 0 || victim >= MAX_CLIENTS)
	{
		return;
	}

	killerIsClient = (killer >= 0 && killer < MAX_CLIENTS) ? qtrue : qfalse;
	vTeam          = ES_Team(victim);

	if (killerIsClient)
	{
		kTeam = ES_Team(killer);
	}

	if (victim == killer)
	{
		if (mod != MOD_SWITCHTEAM)
		{
			es[victim].deathSpree++;
			es[victim].deathTime = now;
		}
		ES_KillSpreeEnd(victim);
		es[victim].killSpree = 0;
	}
	else
	{
		es[victim].deathTime = now;

		if (killerIsClient && vTeam == kTeam)
		{
			// team kill
			ES_KillSpreeEnd(victim);
			es[victim].killSpree = 0;
		}
		else
		{
			if (killerIsClient)
			{
				es_client_t *k = &es[killer];
				es_client_t *v = &es[victim];
				int         deploy, remain;
				float       killDist;

				k->killSpree++;
				k->vs[victim]++;
				k->kills++;
				v->deaths++;

				killDist = floorf(VectorDistance(level.clients[killer].ps.origin, level.clients[victim].ps.origin)) / 39.37f;

				// useful kill: more than half of the victim's respawn time still left
				if (vTeam == TEAM_AXIS || vTeam == TEAM_ALLIES)
				{
					remain = ES_ReinfRemaining(vTeam, &deploy);
					if (remain > 0 && remain >= deploy / 2)
					{
						k->usefulKills++;
					}
				}

				ES_CheckMultiKill(killer, mod);
				ES_KillSpreeEnd(victim);
				ES_DeathSpreeEnd(killer);

				if (ES_IsMultiKillWeapon(mod))
				{
					k->lwKills++;
				}
				if (ES_IsPistol(mod))
				{
					k->pistolKills++;
				}

				switch (mod)
				{
				case MOD_GARAND:
				case MOD_K43:
				case MOD_CARBINE:
				case MOD_KAR98:
					k->rifleKills++;
					break;
				case MOD_GPG40:
				case MOD_M7:
					k->rifleNadeKills++;
					if (killDist > k->rifleNadeFar)
					{
						k->rifleNadeFar = killDist;
					}
					break;
				case MOD_GARAND_SCOPE:
				case MOD_K43_SCOPE:
					k->sniperKills++;
					break;
				case MOD_KNIFE:
				case MOD_KNIFE_KABAR:
				case MOD_BACKSTAB:
					k->knifeKills++;
					break;
				case MOD_AIRSTRIKE:
				case MOD_ARTY:
					k->airKills++;
					break;
				case MOD_LANDMINE:
					k->mineKills++;
					break;
				case MOD_GRENADE_LAUNCHER:
				case MOD_GRENADE_PINEAPPLE:
					k->grenadeKills++;
					break;
				case MOD_PANZERFAUST:
				case MOD_BAZOOKA:
					k->panzerKills++;
					v->panzerDeaths++;
					break;
				case MOD_MORTAR:
				case MOD_MORTAR2:
					k->mortarKills++;
					v->mortarDeaths++;
					break;
				case MOD_MACHINEGUN:
				case MOD_BROWNING:
				case MOD_MG42:
				case MOD_MOBILE_MG42:
				case MOD_MOBILE_BROWNING:
					k->mg42Kills++;
					v->mg42Deaths++;
					break;
				default:
					break;
				}
			}
			else
			{
				es[victim].deaths++;
				ES_KillSpreeEnd(victim);
			}

			es[victim].deathSpree++;
			es[victim].killSpree = 0;

			if (killerIsClient)
			{
				es[killer].deathSpree = 0;
			}
		}
	}

	if (ES_IsLightWeapon(mod) || ES_IsExplosive(mod))
	{
		ES_Assists(victim, killerIsClient ? killer : -1, mod, vTeam, kTeam);
	}
}

/**
 * @brief G_Endstats_ClientSpawn (Lua: et_ClientSpawn)
 */
void G_Endstats_ClientSpawn(int clientNum)
{
	if (clientNum < 0 || clientNum >= MAX_CLIENTS)
	{
		return;
	}

	es[clientNum].killSpree = 0;
	ES_ClearHits(clientNum);

	if (ES_InPlay(clientNum) && es[clientNum].deathTime != 0)
	{
		es[clientNum].deathTotal += level.time - es[clientNum].deathTime;
	}
	es[clientNum].deathTime = 0;
}

/**
 * @brief G_Endstats_ClientDisconnect
 */
void G_Endstats_ClientDisconnect(int clientNum)
{
	if (clientNum < 0 || clientNum >= MAX_CLIENTS)
	{
		return;
	}

	ES_ResetClient(clientNum);
}

/**
 * @brief G_Endstats_Revive
 */
void G_Endstats_Revive(int medic, int revived)
{
	if (!ES_Active() || medic < 0 || medic >= MAX_CLIENTS || revived < 0 || revived >= MAX_CLIENTS)
	{
		return;
	}

	es[medic].revives++;
	es[revived].revived++;
}

/**
 * @brief G_Endstats_Dynamite
 */
void G_Endstats_Dynamite(int clientNum, qboolean planted)
{
	if (!ES_Active() || clientNum < 0 || clientNum >= MAX_CLIENTS)
	{
		return;
	}

	if (planted)
	{
		es[clientNum].dynPlanted++;
	}
	else
	{
		es[clientNum].dynDefused++;
	}
}

/**
 * @brief G_Endstats_Objective
 */
void G_Endstats_Objective(int clientNum, qboolean stolen)
{
	if (!ES_Active() || clientNum < 0 || clientNum >= MAX_CLIENTS)
	{
		return;
	}

	if (stolen)
	{
		es[clientNum].objStolen++;
	}
	else
	{
		es[clientNum].objReturned++;
	}
}

/*
 * output
 */

/**
 * @brief Printable length of a string (color codes do not count)
 */
static int ES_VisLen(const char *s)
{
	int len = 0;

	while (*s)
	{
		if (s[0] == '^' && s[1] && s[1] != '^')
		{
			s += 2;
			continue;
		}
		len++;
		s++;
	}

	return len;
}

/**
 * @brief Float to text with at most two decimals, no trailing zeros
 */
static void ES_FmtNum(float v, char *buf, int size)
{
	int len;

	Com_sprintf(buf, size, "%.2f", v);
	len = (int)strlen(buf);

	while (len > 0 && buf[len - 1] == '0')
	{
		buf[--len] = '\0';
	}
	if (len > 0 && buf[len - 1] == '.')
	{
		buf[len - 1] = '\0';
	}
}

/**
 * @brief ES_Line
 */
static void ES_Line(int id, const char *line, qboolean doLog)
{
	trap_SendServerCommand(id, va("chat \"%s\"", line));

	if (doLog && g_endstatsLog.integer)
	{
		G_LogPrintf("Endstats: %s\n", line);
	}
}

/**
 * @brief Sends an aligned text table to a client (-1 = everybody)
 * @param[in] align 0 = left, 1 = right for each column
 */
static void ES_SendTable(int id, const char *const *colNames, const int *align, es_row_t *rows, int numRows, qboolean doLog)
{
	int  lens[ES_COLS];
	int  width = 1;
	int  r, c, pad;
	char line[MAX_STRING_CHARS];
	char sep[MAX_STRING_CHARS];

	for (c = 0; c < ES_COLS; c++)
	{
		lens[c] = ES_VisLen(colNames[c]);
	}

	for (r = 0; r < numRows; r++)
	{
		for (c = 0; c < ES_COLS; c++)
		{
			int l = ES_VisLen(rows[r].c[c]);

			if (l > lens[c])
			{
				lens[c] = l;
			}
		}
	}

	for (c = 0; c < ES_COLS; c++)
	{
		width += lens[c] + 3;
	}

	if (width > (int)sizeof(sep) - 8)
	{
		width = (int)sizeof(sep) - 8;
	}

	sep[0] = '\0';
	Q_strcat(sep, sizeof(sep), "^7");
	for (c = 0; c < width; c++)
	{
		Q_strcat(sep, sizeof(sep), "-");
	}

	ES_Line(id, sep, doLog);

	// column names
	Q_strncpyz(line, "^7|", sizeof(line));
	for (c = 0; c < ES_COLS; c++)
	{
		Q_strcat(line, sizeof(line), " ");
		Q_strcat(line, sizeof(line), colNames[c]);
		for (pad = lens[c] - ES_VisLen(colNames[c]); pad > 0; pad--)
		{
			Q_strcat(line, sizeof(line), " ");
		}
		Q_strcat(line, sizeof(line), " |");
	}
	ES_Line(id, line, doLog);

	if (numRows > 0)
	{
		ES_Line(id, sep, doLog);

		for (r = 0; r < numRows; r++)
		{
			Q_strncpyz(line, "^7|", sizeof(line));
			for (c = 0; c < ES_COLS; c++)
			{
				pad = lens[c] - ES_VisLen(rows[r].c[c]);

				Q_strcat(line, sizeof(line), " ");
				if (align[c])
				{
					for ( ; pad > 0; pad--)
					{
						Q_strcat(line, sizeof(line), " ");
					}
					Q_strcat(line, sizeof(line), rows[r].c[c]);
				}
				else
				{
					Q_strcat(line, sizeof(line), rows[r].c[c]);
					for ( ; pad > 0; pad--)
					{
						Q_strcat(line, sizeof(line), " ");
					}
				}
				Q_strcat(line, sizeof(line), " ^7|");
			}
			ES_Line(id, line, doLog);
		}
	}

	ES_Line(id, sep, doLog);
}

/**
 * @brief ES_AddRow
 */
static void ES_AddRow(int *n, const char *award, int client, const char *value)
{
	if (*n >= ES_MAX_ROWS)
	{
		return;
	}

	Q_strncpyz(es_rows[*n].c[0], award, ES_CELL);
	Q_strncpyz(es_rows[*n].c[1], level.clients[client].pers.netname, ES_CELL);
	Q_strncpyz(es_rows[*n].c[2], value, ES_CELL);
	(*n)++;
}

/**
 * @brief ES_AddRowInt
 */
static void ES_AddRowInt(int *n, const char *award, int client, int value)
{
	ES_AddRow(n, award, client, va("%i", value));
}

/**
 * @brief ES_AddRowFloat
 */
static void ES_AddRowFloat(int *n, const char *award, int client, float value, const char *suffix)
{
	char num[32];

	ES_FmtNum(value, num, sizeof(num));
	ES_AddRow(n, award, client, va("%s%s", num, suffix));
}

/**
 * @brief The awards table
 */
static void ES_Awards(void)
{
	float mx[ES_NUM_AWARDS + 3];
	int   mxId[ES_NUM_AWARDS + 3];
	float wsMax[5];
	int   wsId[5];
	int   i, j, n = 0;
	int   now = level.time;

	static const int wsList[6] = { WS_LUGER, WS_COLT, WS_MP40, WS_THOMPSON, WS_STEN, WS_MP34 };

	Com_Memset(mx, 0, sizeof(mx));
	Com_Memset(mxId, 0, sizeof(mxId));
	Com_Memset(wsMax, 0, sizeof(wsMax));
	Com_Memset(wsId, 0, sizeof(wsId));

	mx[46] = 100.f;
	mx[48] = 100.f;

	for (i = 0; i < MAX_CLIENTS; i++)
	{
		gclient_t   *cl;
		es_client_t *e;
		int         dg, dr, tdg, tdr, tk, sk, d, k, gibs, timeplayed, deadTotal;
		float       kd, v;

		if (!ES_InPlay(i))
		{
			continue;
		}

		cl = &level.clients[i];
		e  = &es[i];

		ES_KillSpreeEnd(i);
		ES_DeathSpreeEnd(i);

		dg         = cl->sess.damage_given;
		dr         = cl->sess.damage_received;
		tdg        = cl->sess.team_damage_given;
		tdr        = cl->sess.team_damage_received;
		tk         = cl->sess.team_kills;
		sk         = cl->sess.self_kills;
		d          = cl->sess.deaths;
		k          = cl->sess.kills;
		gibs       = cl->sess.gibs;
		timeplayed = cl->sess.time_axis + cl->sess.time_allies;
		deadTotal  = e->deathTotal + (e->deathTime ? now - e->deathTime : 0);
		kd         = (d != 0) ? (float)k / (float)d : (float)(k + 1);

#define ES_MAXI(idx, value) \
	do { v = (float)(value); if (v > mx[idx]) { mx[idx] = v; mxId[idx] = i; } } while (0)

		ES_MAXI(1, dg);
		ES_MAXI(2, dr);
		ES_MAXI(3, tdg);
		ES_MAXI(4, tdr);
		ES_MAXI(5, tk);
		ES_MAXI(6, sk);
		ES_MAXI(7, d);

		if (k > 10 && timeplayed > 0)
		{
			ES_MAXI(8, k / ((timeplayed / 1000.f) / 60.f));
		}

		// quickest light weapon multikill: most kills, then the shortest time
		if (e->mkBest >= (int)mx[9])
		{
			if (e->mkBest > (int)mx[9])
			{
				mx[9]   = (float)e->mkBest;
				mx[10]  = (float)e->mkBestTime;
				mxId[9] = mxId[10] = i;
			}
			else if (e->mkBestTime < (int)mx[10])
			{
				mx[10]  = (float)e->mkBestTime;
				mxId[9] = mxId[10] = i;
			}
		}

		ES_MAXI(11, e->rifleNadeFar);
		ES_MAXI(12, e->lwKills);
		ES_MAXI(13, e->pistolKills);
		ES_MAXI(14, e->rifleKills);
		ES_MAXI(15, e->rifleNadeKills);
		ES_MAXI(16, e->sniperKills);
		ES_MAXI(17, e->knifeKills);
		ES_MAXI(18, e->airKills);
		ES_MAXI(19, e->mineKills);
		ES_MAXI(20, e->grenadeKills);
		ES_MAXI(21, e->panzerKills);
		ES_MAXI(22, e->mortarKills);
		ES_MAXI(23, e->panzerDeaths);
		ES_MAXI(24, e->mortarDeaths);
		ES_MAXI(25, e->multiKills);
		ES_MAXI(26, e->mg42Kills);
		ES_MAXI(27, e->mg42Deaths);
		ES_MAXI(28, e->revives);
		ES_MAXI(29, e->revived);

		if (k > 9)
		{
			ES_MAXI(30, kd);
		}

		ES_MAXI(31, e->dynPlanted);
		ES_MAXI(32, e->dynDefused);
		ES_MAXI(33, e->doubleKills - e->multiKills);
		ES_MAXI(34, e->bestKillSpree);
		ES_MAXI(35, e->bestDeathSpree);
		ES_MAXI(36, e->objStolen);
		ES_MAXI(37, e->objReturned);
		ES_MAXI(38, gibs);
		ES_MAXI(39, e->assists);
		ES_MAXI(40, e->killsteals);
		ES_MAXI(41, e->hsKills);

		if (dg > 1400 && timeplayed > 0)
		{
			ES_MAXI(42, dg / ((timeplayed / 1000.f) / 60.f));
		}

		// tank: damage received per death
		if (dr > 2000)
		{
			float ratio = (d != 0) ? ((float)dr / (float)d) / 130.f : ((float)dr + 1.f) / 130.f;

			if (ratio > 3.f)
			{
				ES_MAXI(43, ratio);
			}
		}

		ES_MAXI(44, e->usefulKills);

		if (timeplayed > 600000)
		{
			float pct = ((float)deadTotal / (float)timeplayed) * 100.f;

			if (pct > mx[45])
			{
				mx[45]   = pct;
				mxId[45] = i;
				mx[47]   = (float)deadTotal;
			}
			if (pct < mx[46])
			{
				mx[46]   = pct;
				mxId[46] = i;
				mx[48]   = (float)deadTotal;
			}
		}
	}

#undef ES_MAXI

	for (j = 1; j <= ES_NUM_AWARDS; j++)
	{
		const char *name = es_names[j];

		if (!(mx[j] > 1.f) || (j == 46 && mx[j] == 100.f))
		{
			continue;
		}

		if (j == 10 || j == 25 || j == 33 || j == 42)
		{
			continue;  // shown together with another award
		}

		if (j == 1)
		{
			ES_AddRowInt(&n, name, mxId[1], (int)mx[1]);
			if (mx[42] > 1.f)
			{
				ES_AddRowFloat(&n, es_names[42], mxId[42], mx[42], "");
			}
		}
		else if (j == 8)
		{
			ES_AddRowFloat(&n, name, mxId[8], mx[8], "");
		}
		else if (j == 9)
		{
			if (mx[33] > 1.f)
			{
				ES_AddRowInt(&n, es_names[33], mxId[33], (int)mx[33]);
			}
			if (mx[25] > 1.f)
			{
				ES_AddRowInt(&n, es_names[25], mxId[25], (int)mx[25]);
			}
			{
				char t[32];

				ES_FmtNum(mx[10] / 1000.f, t, sizeof(t));
				ES_AddRow(&n, name, mxId[9], va("%i ^7kills in %ss", (int)mx[9], t));
			}
		}
		else if (j == 11)
		{
			ES_AddRowFloat(&n, name, mxId[11], mx[11], " ^7m");
		}
		else if (j == 43)
		{
			char t[32];

			ES_FmtNum(mx[43], t, sizeof(t));
			ES_AddRow(&n, name, mxId[43], va("^7Damage received vs death ratio: %s^7x", t));
		}
		else if (j == 45 || j == 46)
		{
			char p[32], m[32];

			ES_FmtNum(mx[j], p, sizeof(p));
			ES_FmtNum(mx[j + 2] / 60000.f, m, sizeof(m));
			ES_AddRow(&n, name, mxId[j], va("%s ^7percent, %s ^7min", p, m));
		}
		else
		{
			ES_AddRowInt(&n, name, mxId[j], (int)mx[j]);
		}
	}

	// weapon statistics: light weapons (pistols + SMGs)
	for (i = 0; i < MAX_CLIENTS; i++)
	{
		unsigned int hits = 0, shots = 0, hs = 0;

		if (!ES_InPlay(i))
		{
			continue;
		}

		for (j = 0; j < 6; j++)
		{
			weapon_stat_t *ws = &level.clients[i].sess.aWeaponStats[wsList[j]];

			shots += ws->atts;
			hits  += ws->hits;
			hs    += ws->headshots;
		}

		if (shots > 100)
		{
			float acc = ((float)hits / (float)shots) * 100.f;

			if (acc > wsMax[1])
			{
				wsMax[1] = acc;
				wsId[1]  = i;
			}
		}
		if (hits > 10 && shots > 100)
		{
			float hacc = ((float)hs / (float)hits) * 100.f;

			if (hacc > wsMax[2])
			{
				wsMax[2] = hacc;
				wsId[2]  = i;
			}
		}
		if ((float)hs > wsMax[3])
		{
			wsMax[3] = (float)hs;
			wsId[3]  = i;
		}
		if ((float)shots > wsMax[4])
		{
			wsMax[4] = (float)shots;
			wsId[4]  = i;
		}
	}

	if (wsMax[1] > 1.f)
	{
		ES_AddRowFloat(&n, "Highest light weapons accuracy", wsId[1], wsMax[1], " percent");
	}
	if (wsMax[2] > 1.f)
	{
		ES_AddRowFloat(&n, "Highest headshot accuracy", wsId[2], wsMax[2], " percent");
	}
	if (wsMax[3] > 1.f)
	{
		ES_AddRowInt(&n, "Most headshots", wsId[3], (int)wsMax[3]);
	}
	if (wsMax[4] > 1.f)
	{
		ES_AddRowInt(&n, "Most bullets fired", wsId[4], (int)wsMax[4]);
	}

	{
		static const char *const cols[ES_COLS]  = { "Award", "Player", "Value" };
		static const int         align[ES_COLS] = { 0, 1, 1 };

		ES_SendTable(-1, cols, align, es_rows, n, qtrue);
	}
}

/**
 * @brief Per player: kills / deaths against every opponent
 */
static void ES_VersusStats(void)
{
	int p;

	for (p = 0; p < MAX_CLIENTS; p++)
	{
		int                      order[MAX_CLIENTS];
		int                      num = 0, e, i, j;
		int                      topPrey = 0, preyId = -1, topEnemy = 0, enemyId = -1;
		int                      n = 0;
		static const char *const cols[ES_COLS]  = { "Player", "Kills", "Deaths" };
		static const int         align[ES_COLS] = { 0, 1, 1 };

		if (!ES_InPlay(p) || (g_entities[p].r.svFlags & SVF_BOT))
		{
			continue;
		}

		trap_SendServerCommand(p, va("cpm \"^zKills: ^1%i ^z- Deaths: ^1%i ^z- Damage given: ^1%i\"",
		                             es[p].kills, es[p].deaths, level.clients[p].sess.damage_given));

		for (e = 0; e < MAX_CLIENTS; e++)
		{
			if (e == p || !ES_InPlay(e) || ES_Team(e) == ES_Team(p))
			{
				continue;
			}

			if (es[p].vs[e] > topPrey)
			{
				topPrey = es[p].vs[e];
				preyId  = e;
			}
			if (es[e].vs[p] > topEnemy)
			{
				topEnemy = es[e].vs[p];
				enemyId  = e;
			}

			if (es[p].vs[e] || es[e].vs[p])
			{
				order[num++] = e;
			}
		}

		// sort by kills, highest first
		for (i = 1; i < num; i++)
		{
			int key = order[i];

			for (j = i - 1; j >= 0 && es[p].vs[order[j]] < es[p].vs[key]; j--)
			{
				order[j + 1] = order[j];
			}
			order[j + 1] = key;
		}

		for (i = 0; i < num && n < ES_MAX_ROWS; i++)
		{
			Q_strncpyz(es_rows[n].c[0], level.clients[order[i]].pers.netname, ES_CELL);
			Q_strncpyz(es_rows[n].c[1], va("%i", es[p].vs[order[i]]), ES_CELL);
			Q_strncpyz(es_rows[n].c[2], va("%i", es[order[i]].vs[p]), ES_CELL);
			n++;
		}

		ES_SendTable(p, cols, align, es_rows, n, qfalse);

		if (topPrey > 3 && preyId >= 0)
		{
			trap_SendServerCommand(p, va("cpm \"^zEasiest prey: %s^z- Kills: ^1%i\"", level.clients[preyId].pers.netname, topPrey));
		}
		if (topEnemy > 3 && enemyId >= 0)
		{
			trap_SendServerCommand(p, va("cpm \"^zWorst enemy: %s^z- Deaths: ^1%i\"", level.clients[enemyId].pers.netname, topEnemy));
		}
	}
}

/**
 * @brief Called every frame during the intermission, shows the stats once
 */
void G_Endstats_Intermission(void)
{
	if (es_shown || !g_endstats.integer || !level.intermissiontime)
	{
		return;
	}

	if (level.time - level.intermissiontime < g_endstatsDelay.integer)
	{
		return;
	}

	es_shown = qtrue;

	ES_Awards();

	if (g_endstatsVs.integer)
	{
		ES_VersusStats();
	}
}
