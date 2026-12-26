/*
 * Wolfenstein: Enemy Territory GPL Source Code
 * Copyright (C) 1999-2010 id Software LLC, a ZeniMax Media company.
 *
 * ET: Legacy
 * Copyright (C) 2012-2024 ET:Legacy team <mail@etlegacy.com>
 *
 * This file is part of ET: Legacy - http://www.etlegacy.com
 *
 * ET: Legacy is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * ET: Legacy is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with ET: Legacy. If not, see <http://www.gnu.org/licenses/>.
 *
 * In addition, Wolfenstein: Enemy Territory GPL Source Code is also
 * subject to certain additional terms. You should have received a copy
 * of these additional terms immediately following the terms and conditions
 * of the GNU General Public License which accompanied the source code.
 * If not, please request a copy in writing from id Software at the address below.
 *
 * id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.
 */
/**
 * @file g_svcmds.c
 * @brief Holds commands that can be executed by the server console,
 *        but not remote clients
 */

#include "g_local.h"

#include <time.h>

#ifdef FEATURE_OMNIBOT
#include "g_etbot_interface.h"
#endif

#ifdef FEATURE_LUA
#include "g_lua.h"
#endif

/*
==============================================================================
PACKET FILTERING

You can add or remove addresses from the filter list with:

addip <ip>
removeip <ip>

The ip address is specified in dot format, and you can use '*' to match any value
so you can specify an entire class C network with "addip 192.246.40.*"

Removeip will only remove an address specified exactly the same way.  You cannot addip a subnet, then removeip a single host.

listip
Prints the current list of filters.

g_filterban <0 or 1>

If 1 (the default), then ip addresses matching the current list will be prohibited from entering the game.  This is the default setting.

If 0, then only addresses matching the list will be allowed.  This lets you easily set up a private game, or a game that only allows players from your local network.

TTimo NOTE: GUID functions are copied over from the model of IP banning,
used to enforce max lives independently from server reconnect and team changes (Xian)

TTimo NOTE: for persistence, bans are stored in g_banIPs cvar MAX_CVAR_VALUE_STRING
The size of the cvar string buffer is limiting the banning to around 20 masks
this could be improved by putting some g_banIPs2 g_banIps3 etc. maybe
still, you should rely on PB for banning instead
==============================================================================
*/

typedef struct ipGUID_s
{
	char compare[33];
} ipGUID_t;

#define MAX_IPFILTERS   1024

typedef struct ipFilterList_s
{
	ipFilter_t ipFilters[MAX_IPFILTERS];
	int numIPFilters;
	char cvarIPList[32];
} ipFilterList_t;

static ipFilterList_t ipFilters;
static ipFilterList_t ipMaxLivesFilters;

static ipGUID_t guidMaxLivesFilters[MAX_IPFILTERS];
static int      numMaxLivesFilters = 0;

/**
 * @brief StringToFilter
 * @param[in,out] s
 * @param[out] f
 * @return
 */
qboolean StringToFilter(const char *s, ipFilter_t *f)
{
	char num[128];
	int  i, j;
	byte b[4];
	byte m[4];

	for (i = 0 ; i < 4 ; i++)
	{
		b[i] = 0;
		m[i] = 0;
	}

	for (i = 0 ; i < 4 ; i++)
	{
		if (*s < '0' || *s > '9')
		{
			if (*s == '*')     // 'match any'
			{   // b[i] and m[i] to 0
				s++;
				if (!*s)
				{
					break;
				}
				s++;
				continue;
			}
			G_Printf("Bad filter address: %s\n", s);
			return qfalse;
		}

		j = 0;
		while (*s >= '0' && *s <= '9')
		{
			num[j++] = *s++;
		}
		num[j] = 0;
		b[i]   = Q_atoi(num);
		m[i]   = 255;

		if (!*s)
		{
			break;
		}
		s++;
	}

	f->mask    = *(unsigned *)m;
	f->compare = *(unsigned *)b;

	return qtrue;
}

/**
 * @brief UpdateIPBans
 * @param[in] ipFilterList
 */
static void UpdateIPBans(ipFilterList_t *ipFilterList)
{
	byte b[4];
	byte m[4];
	int  i, j;
	char iplist_final[MAX_CVAR_VALUE_STRING];
	char ip[64];

	*iplist_final = 0;
	for (i = 0 ; i < ipFilterList->numIPFilters ; i++)
	{
		if (ipFilterList->ipFilters[i].compare == 0xffffffff)
		{
			continue;
		}

		*(unsigned *)b = ipFilterList->ipFilters[i].compare;
		*(unsigned *)m = ipFilterList->ipFilters[i].mask;
		*ip            = 0;
		for (j = 0; j < 4 ; j++)
		{
			if (m[j] != 255)
			{
				Q_strcat(ip, sizeof(ip), "*");
			}
			else
			{
				Q_strcat(ip, sizeof(ip), va("%i", b[j]));
			}
			Q_strcat(ip, sizeof(ip), (j < 3) ? "." : " ");
		}
		if (strlen(iplist_final) + strlen(ip) < MAX_CVAR_VALUE_STRING)
		{
			Q_strcat(iplist_final, sizeof(iplist_final), ip);
		}
		else
		{
			Com_Printf("%s overflowed at MAX_CVAR_VALUE_STRING\n", ipFilterList->cvarIPList);
			break;
		}
	}

	trap_Cvar_Set(ipFilterList->cvarIPList, iplist_final);
}

/**
 * @brief PrintMaxLivesGUID
 */
void PrintMaxLivesGUID(void)
{
	int i;

	for (i = 0 ; i < numMaxLivesFilters ; i++)
	{
		G_LogPrintf("%i. %s\n", i, guidMaxLivesFilters[i].compare);
	}
	G_LogPrintf("--- End of list\n");
}

/**
 * @brief G_FilterPacket
 * @param[in] ipFilterList
 * @param[in] from
 * @return
 */
qboolean G_FilterPacket(ipFilterList_t *ipFilterList, char *from)
{
	int      i = 0;
	unsigned in;
	byte     m[4] = { 0 };
	char     *p   = from;

	while (*p && i < 4)
	{
		m[i] = 0;
		while (*p >= '0' && *p <= '9')
		{
			m[i] = m[i] * 10 + (*p - '0');
			p++;
		}
		if (!*p || *p == ':')
		{
			break;
		}
		i++;
		p++;
	}

	in = *(unsigned *)m;

	for (i = 0; i < ipFilterList->numIPFilters; i++)
	{
		if ((in & ipFilterList->ipFilters[i].mask) == ipFilterList->ipFilters[i].compare)
		{
			return g_filterBan.integer != 0;
		}
	}

	return g_filterBan.integer == 0;
}

/**
 * @brief G_FilterIPBanPacket
 * @param[in] from
 * @return
 */
qboolean G_FilterIPBanPacket(char *from)
{
	return(G_FilterPacket(&ipFilters, from));
}

/**
 * @brief G_FilterMaxLivesIPPacket
 * @param[in] from
 * @return
 */
qboolean G_FilterMaxLivesIPPacket(char *from)
{
	return(G_FilterPacket(&ipMaxLivesFilters, from));
}

/**
 * @brief Check to see if the user is trying to sneak back in with g_enforcemaxlives enabled
 *
 * @param[in] from
 */
qboolean G_FilterMaxLivesPacket(char *from)
{
	int i;

	for (i = 0; i < numMaxLivesFilters; i++)
	{
		if (!Q_stricmp(guidMaxLivesFilters[i].compare, from))
		{
			return 1;
		}
	}
	return 0;
}

/**
 * @brief AddIP
 * @param[in] ipFilterList
 * @param[in] str
 */
void AddIP(ipFilterList_t *ipFilterList, const char *str)
{
	int i;

	for (i = 0; i < ipFilterList->numIPFilters; i++)
	{
		if (ipFilterList->ipFilters[i].compare == 0xffffffff)
		{
			break;      // free spot
		}
	}

	if (i == ipFilterList->numIPFilters)
	{
		if (ipFilterList->numIPFilters == MAX_IPFILTERS)
		{
			G_Printf("IP filter list is full\n");
			return;
		}
		ipFilterList->numIPFilters++;
	}

	if (!StringToFilter(str, &ipFilterList->ipFilters[i]))
	{
		ipFilterList->ipFilters[i].compare = 0xffffffffu;
	}

	UpdateIPBans(ipFilterList);
}

/**
 * @brief AddIPBan
 * @param[in] str
 */
void AddIPBan(const char *str)
{
	AddIP(&ipFilters, str);
}

/**
 * @brief AddMaxLivesBan
 * @param[in] str
 */
void AddMaxLivesBan(const char *str)
{
	AddIP(&ipMaxLivesFilters, str);
}

/**
 * @brief >ith g_enforcemaxlives enabled, this adds a client GUID to a list
 * that prevents them from quitting and reconnecting
 *
 * @param[in] str
 */
void AddMaxLivesGUID(const char *str)
{
	if (numMaxLivesFilters == MAX_IPFILTERS)
	{
		G_Printf("MaxLives GUID filter list is full\n");
		return;
	}
	Q_strncpyz(guidMaxLivesFilters[numMaxLivesFilters].compare, str, 33);
	numMaxLivesFilters++;
}

/**
 * @brief G_ProcessIPBans
 */
void G_ProcessIPBans(void)
{
	char *s, *t;
	char str[MAX_CVAR_VALUE_STRING];

	ipFilters.numIPFilters = 0;
	Q_strncpyz(ipFilters.cvarIPList, "g_banIPs", sizeof(ipFilters.cvarIPList));

	Q_strncpyz(str, g_banIPs.string, sizeof(str));

	for (t = s = g_banIPs.string; *t; /* */)
	{
		s = strchr(s, ' ');
		if (!s)
		{
			break;
		}
		while (*s == ' ')
			*s++ = 0;
		if (*t)
		{
			AddIP(&ipFilters, t);
		}
		t = s;
	}
}

/**
 * @brief Svcmd_AddIP_f
 */
void Svcmd_AddIP_f(void)
{
	char str[MAX_TOKEN_CHARS];

	if (trap_Argc() < 2)
	{
		G_Printf("Usage:  addip <ip-mask>\n");
		return;
	}

	trap_Argv(1, str, sizeof(str));

	AddIP(&ipFilters, str);
}

/**
 * @brief Svcmd_RemoveIP_f
 */
void Svcmd_RemoveIP_f(void)
{
	ipFilter_t f;
	int        i;
	char       str[MAX_TOKEN_CHARS];

	if (trap_Argc() < 2)
	{
		G_Printf("Usage:  removeip <ip-mask>\n");
		return;
	}

	trap_Argv(1, str, sizeof(str));

	if (!StringToFilter(str, &f))
	{
		return;
	}

	for (i = 0 ; i < ipFilters.numIPFilters ; i++)
	{
		if (ipFilters.ipFilters[i].mask == f.mask   &&
		    ipFilters.ipFilters[i].compare == f.compare)
		{
			ipFilters.ipFilters[i].compare = 0xffffffffu;
			G_Printf("Removed\n");

			UpdateIPBans(&ipFilters);
			return;
		}
	}

	G_Printf("Didn't find %s\n", str);
}

/**
 * @brief Svcmd_ListIp_f
 */
void Svcmd_ListIp_f(void)
{
	trap_SendConsoleCommand(EXEC_INSERT, "g_banIPs\n");
}

/**
 * @brief Clears out the entire list maxlives enforcement banlist
 */
void ClearMaxLivesBans()
{
	int i;

	for (i = 0; i < numMaxLivesFilters; i++)
	{
		guidMaxLivesFilters[i].compare[0] = '\0';
	}
	numMaxLivesFilters = 0;

	ipMaxLivesFilters.numIPFilters = 0;
	Q_strncpyz(ipMaxLivesFilters.cvarIPList, "g_maxlivesbanIPs", sizeof(ipMaxLivesFilters.cvarIPList));
}

/**
 * @var names of enum entityType_t for Svcmd_EntityList_f
 */
const char *enttypenames[] =
{
	"ET_GENERAL",
	"ET_PLAYER",
	"ET_ITEM",
	"ET_MISSILE",
	"ET_MOVER",
	"ET_BEAM",
	"ET_PORTAL",
	"ET_SPEAKER",
	"unused ent type",              // ET_PUSH_TRIGGER
	"ET_TELEPORT_TRIGGER",
	"ET_INVISIBLE",
	"unused ent type",              // ET_CONCUSSIVE_TRIGGER
	"ET_OID_TRIGGER",
	"ET_EXPLOSIVE_INDICATOR",

	"ET_EXPLOSIVE",
	"unused ent type",              // ET_EF_SPOTLIGHT
	"ET_ALARMBOX",
	"ET_CORONA",
	"ET_TRAP",

	"ET_GAMEMODEL",
	"unused ent type",              // ET_FOOTLOCKER

	"ET_FLAMEBARREL",
	"unused ent type",              // ET_FP_PARTS

	"unused ent type",              // ET_FIRE_COLUMN
	"unused ent type",              // ET_FIRE_COLUMN_SMOKE
	"ET_RAMJET",

	"ET_FLAMETHROWER_CHUNK",

	"unused ent type",              // ET_EXPLO_PART

	"ET_PROP",

	"unused ent type",              // ET_AI_EFFECT

	"ET_CAMERA",
	"unused ent type",              // ET_MOVERSCALED

	"ET_CONSTRUCTIBLE_INDICATOR",
	"ET_CONSTRUCTIBLE",
	"ET_CONSTRUCTIBLE_MARKER",
	"unused ent type",              // ET_BOMB
	"unused ent type",              // ET_WAYPOINT
	"ET_BEAM_2",
	"ET_TANK_INDICATOR",
	"ET_TANK_INDICATOR_DEAD",

	"unused ent type",              // ET_BOTGOAL_INDICATOR
	"ET_CORPSE",
	"ET_SMOKER",

	"ET_TEMPHEAD",
	"ET_MG42_BARREL",
	"ET_TEMPLEGS",
	"ET_TRIGGER_MULTIPLE",
	"ET_TRIGGER_FLAGONLY",
	"ET_TRIGGER_FLAGONLY_MULTIPLE",
	"ET_GAMEMANAGER",
	"ET_AAGUN",
	"ET_CABINET_H",
	"ET_CABINET_A",
	"ET_HEALER",
	"ET_SUPPLIER",

	"unused ent type",             // ET_LANDMINE_HINT
	"unused ent type",             // ET_ATTRACTOR_HINT
	"unused ent type",             // ET_SNIPER_HINT
	"ET_EBS_SHOUTCAST",

	"ET_COMMANDMAP_MARKER",

	"ET_WOLF_OBJECTIVE",

	"ET_AIRSTRIKE_PLANE",

	"ET_EVENTS"
};

/**
 * @brief prints a list of used - or when any param is added for all entities with following info
 *        - entnum (color red -> neverFree)
 *        - entity type OR event OR freed
 *        - classname
 *        - neverFree
 */
void Svcmd_EntityList_f(void)
{
	int       e, entsFree = 0;
	gentity_t *check = g_entities;
	char      line[128];

	G_Printf("^7 No.: ^3Type^7/^2Event^7/(freed)          ^7Classname                 ^1Target                        ^2Targetname                    ^2TNH\n");

	for (e = 0; e < MAX_GENTITIES ; e++, check++)
	{
		if (!check->inuse)
		{
			if (trap_Argc() > 1)
			{
				G_Printf("^2%4i:^7 %s %s\n", e, check->classname, check->targetname);
			}
			entsFree++;
			continue;
		}

		Com_Memset(line, 0, sizeof(line));

		// print the ents which are in use
		//Q_strcat(line, sizeof(line), va("^7%4i: ", e));

		if (check->neverFree)
		{
			Com_sprintf(line, 128, "^1%4i: ", e);
		}
		else
		{
			Com_sprintf(line, 128, "^7%4i: ", e);
		}

		if (check->s.eType <= ET_EVENTS) // print events
		{
			Q_strcat(line, sizeof(line), va("^3%-27s^7", enttypenames[check->s.eType]));
		}
		else
		{
			Q_strcat(line, sizeof(line), va("^2%-27s^7", eventnames[check->s.eType - ET_EVENTS]));
		}

		if (check->classname)
		{
			G_Printf("%s %-25s ^1%-29s ^2%-29s^7 %i\n", line, check->classname, check->target, check->targetname, check->targetnamehash);
		}
		else
		{
			G_Printf("%s *unknown classname* %s\n", line, check->targetname);
		}
	}
	G_Printf("^2%4i: num_entities - %4i: entities not in use\n", level.num_entities, entsFree);
}

/**
 * @brief ClientForString
 * @param[in] s
 * @return
 *
 * @note If a player is called '3' and there are only 2 players
 * on the server (clientnum 0 and 1)
 * this function will say 'client 3 is not connected'
 * solution: first check for usernames, if none is found, check for slotnumbers
 */
gclient_t *ClientForString(const char *s)
{
	gclient_t *cl;
	int       i;

	// check for a name match
	for (i = 0 ; i < level.maxclients ; i++)
	{
		cl = &level.clients[i];
		if (cl->pers.connected == CON_DISCONNECTED)
		{
			continue;
		}
		if (!Q_stricmp(cl->pers.netname, s))
		{
			return cl;
		}
	}

	// numeric values are just slot numbers
	if (s[0] >= '0' && s[0] <= '9')
	{
		int idnum = Q_atoi(s);

		if (idnum < 0 || idnum >= level.maxclients)
		{
			Com_Printf("Bad client slot: %i\n", idnum);
			return NULL;
		}

		cl = &level.clients[idnum];
		if (cl->pers.connected == CON_DISCONNECTED)
		{
			G_Printf("Client %i is not connected\n", idnum);
			return NULL;
		}
		return cl;
	}

	G_Printf("User %s is not on the server\n", s);

	return NULL;
}

/**
 * @brief G_Is_SV_Running
 * @return
 */
static qboolean G_Is_SV_Running(void)
{
	char cvar[MAX_TOKEN_CHARS];

	trap_Cvar_VariableStringBuffer("sv_running", cvar, sizeof(cvar));
	return (qboolean)(atoi(cvar));
}

/**
 * @brief G_GetPlayerByNum
 * @param[in] clientNum
 * @return
 */
gclient_t *G_GetPlayerByNum(int clientNum)
{
	gclient_t *cl;

	// make sure server is running
	if (!G_Is_SV_Running())
	{
		return NULL;
	}

	if (trap_Argc() < 2)
	{
		G_Printf("No player specified\n");
		return NULL;
	}

	if (clientNum < 0 || clientNum >= level.maxclients)
	{
		Com_Printf("Bad client slot: %i\n", clientNum);
		return NULL;
	}

	cl = &level.clients[clientNum];

	if (cl->pers.connected == CON_DISCONNECTED)
	{
		G_Printf("Client %i is not connected\n", clientNum);
		return NULL;
	}

	return cl;
}

/**
 * @brief G_GetPlayerByName
 * @param[in] name
 * @return
 */
gclient_t *G_GetPlayerByName(const char *name)
{
	int       i;
	gclient_t *cl;
	char      cleanName[64];

	// make sure server is running
	if (!G_Is_SV_Running())
	{
		return NULL;
	}

	if (trap_Argc() < 2)
	{
		G_Printf("No player specified\n");
		return NULL;
	}

	for (i = 0; i < level.numConnectedClients; i++)
	{
		cl = &level.clients[level.sortedClients[i]];

		if (!Q_stricmp(cl->pers.netname, name))
		{
			return cl;
		}

		Q_strncpyz(cleanName, cl->pers.netname, sizeof(cleanName));
		Q_CleanStr(cleanName);
		if (!Q_stricmp(cleanName, name))
		{
			return cl;
		}
	}

	G_Printf("Player %s is not on the server\n", name);

	return NULL;
}

#ifdef FEATURE_OMNIBOT
/**
 * Bots sent to spectator with putteam stay in spectator across map changes and map_restart.
 * The game module is reloaded on a map change, so the list lives in a cvar (cvars survive map changes).
 * Cvar values are limited to MAX_CVAR_VALUE_STRING (256), so each bot is stored as a short tag
 * (8 hex chars of its name-derived guid) instead of the full guid.
 */
#define BOTSPEC_CVAR      "g_botSpecList"
#define BOTSPEC_TAG_LEN   8

/**
 * @brief Reads the next space separated tag from the spectator list
 * @param[in,out] pos position in the list, advanced past the tag
 * @param[out]    tag buffer of at least BOTSPEC_TAG_LEN + 1 chars
 * @return qfalse at the end of the list
 */
static qboolean G_BotSpecNextTag(const char **pos, char *tag)
{
	int len = 0;

	while (**pos == ' ')
	{
		(*pos)++;
	}

	if (!**pos)
	{
		return qfalse;
	}

	while (**pos && **pos != ' ')
	{
		if (len < BOTSPEC_TAG_LEN)
		{
			tag[len++] = **pos;
		}
		(*pos)++;
	}

	tag[len] = '\0';
	return qtrue;
}

/**
 * @brief Builds the short tag used to identify a bot in the spectator list
 * @param[in]  cl  bot client
 * @param[out] tag buffer of at least BOTSPEC_TAG_LEN + 1 chars
 * @return qfalse if the client has no usable guid
 */
static qboolean G_BotSpecTag(const gclient_t *cl, char *tag)
{
	// bot guids look like "OMNIBOT" + 25 hex chars (see Bot_MakeNameGuid)
	if (Q_stricmpn(cl->pers.cl_guid, "OMNIBOT", 7) || strlen(cl->pers.cl_guid) < 7 + BOTSPEC_TAG_LEN)
	{
		return qfalse;
	}

	Q_strncpyz(tag, cl->pers.cl_guid + 7, BOTSPEC_TAG_LEN + 1);
	return qtrue;
}

/**
 * @brief Checks if a bot has to stay in spectator (set with putteam <bot> s)
 * @param[in] cl
 * @return qtrue if the bot is on the spectator list
 */
qboolean G_BotSpecLocked(const gclient_t *cl)
{
	char       tag[BOTSPEC_TAG_LEN + 1];
	char       tok[BOTSPEC_TAG_LEN + 1];
	char       list[MAX_CVAR_VALUE_STRING];
	const char *pos = list;

	if (!G_BotSpecTag(cl, tag))
	{
		return qfalse;
	}

	trap_Cvar_VariableStringBuffer(BOTSPEC_CVAR, list, sizeof(list));

	while (G_BotSpecNextTag(&pos, tok))
	{
		if (!Q_stricmp(tok, tag))
		{
			return qtrue;
		}
	}

	return qfalse;
}

/**
 * @brief Adds a bot to / removes a bot from the spectator list
 * @param[in] cl
 * @param[in] lock qtrue to keep the bot in spectator, qfalse to release it
 */
void G_BotSpecLockSet(const gclient_t *cl, qboolean lock)
{
	char       tag[BOTSPEC_TAG_LEN + 1];
	char       tok[BOTSPEC_TAG_LEN + 1];
	char       list[MAX_CVAR_VALUE_STRING];
	char       newList[MAX_CVAR_VALUE_STRING] = { 0 };
	const char *pos                           = list;

	if (!G_BotSpecTag(cl, tag))
	{
		return;
	}

	trap_Cvar_VariableStringBuffer(BOTSPEC_CVAR, list, sizeof(list));

	// rebuild the list without this bot
	while (G_BotSpecNextTag(&pos, tok))
	{
		if (Q_stricmp(tok, tag))
		{
			if (newList[0])
			{
				Q_strcat(newList, sizeof(newList), " ");
			}
			Q_strcat(newList, sizeof(newList), tok);
		}
	}

	if (lock)
	{
		// +1 for the separator, +1 for the terminator
		if (strlen(newList) + 1 + BOTSPEC_TAG_LEN + 1 > sizeof(newList))
		{
			G_Printf("putteam: spectator bot list is full, %s^7 will not stay in spectator after a map change\n", cl->pers.netname);
		}
		else
		{
			if (newList[0])
			{
				Q_strcat(newList, sizeof(newList), " ");
			}
			Q_strcat(newList, sizeof(newList), tag);
		}
	}

	trap_Cvar_Set(BOTSPEC_CVAR, newList);
}
#endif // FEATURE_OMNIBOT

/**
 * @brief Moves a client to the given team, trying to keep the previous
 * selected weapons or equivalent ones if no one were selected
 * @param[in] cl
 * @param[in] teamStr team string as understood by SetTeam (r/red/axis, b/blue/allies, s/spectator)
 */
static void Svcmd_ForceClientTeam(gclient_t *cl, const char *teamStr)
{
	int w  = 0;
	int w2 = 0;

	// "swap" team, try to keep the previous selected weapons or equivalent if no one were selected
	if (cl->sess.sessionTeam != TEAM_SPECTATOR)
	{
		// primary weapon
		w = cl->sess.playerWeapon;

		if (GetWeaponTableData(cl->sess.playerWeapon)->weapEquiv)
		{
			w = GetWeaponTableData(cl->sess.playerWeapon)->weapEquiv;
		}

		// secondary weapon
		w2 = cl->sess.playerWeapon2;

		if (GetWeaponTableData(cl->sess.playerWeapon2)->weapEquiv)
		{
			w2 = GetWeaponTableData(cl->sess.playerWeapon2)->weapEquiv;
		}
	}

	SetTeam(&g_entities[cl - level.clients], teamStr, qtrue, w, w2, qtrue);
}

/**
 * @brief Svcmd_ForceTeam_f
 * @details <code>forceteam \<player\> \<team\></code>
 */
void Svcmd_ForceTeam_f(void)
{
	gclient_t *cl;
	char      str[MAX_TOKEN_CHARS];

	// find the player
	trap_Argv(1, str, sizeof(str));
	cl = ClientForString(str);
	if (!cl)
	{
		return;
	}

	// set the team
	trap_Argv(2, str, sizeof(str));

	Svcmd_ForceClientTeam(cl, str);
}

/**
 * @brief Converts a team string used by putteam to a team
 * @param[in]  str          team string: r (red, axis), b (blue, allies) or s (spectator)
 * @param[out] setTeamStr   team string as understood by SetTeam
 * @param[out] teamLabel    team name for the output
 * @return TEAM_AXIS, TEAM_ALLIES, TEAM_SPECTATOR or TEAM_FREE if the string is not a valid team
 */
static team_t Svcmd_TeamForString(const char *str, const char **setTeamStr, const char **teamLabel)
{
	if (!Q_stricmp(str, "r") || !Q_stricmp(str, "red") || !Q_stricmp(str, "axis"))
	{
		*setTeamStr = "axis";
		*teamLabel  = "Axis";
		return TEAM_AXIS;
	}

	if (!Q_stricmp(str, "b") || !Q_stricmp(str, "blue") || !Q_stricmp(str, "allies"))
	{
		*setTeamStr = "allies";
		*teamLabel  = "Allies";
		return TEAM_ALLIES;
	}

	if (!Q_stricmp(str, "s") || !Q_stricmp(str, "spec") || !Q_stricmp(str, "spectator"))
	{
		*setTeamStr = "spectator";
		*teamLabel  = "Spectators";
		return TEAM_SPECTATOR;
	}

	return TEAM_FREE;
}

/**
 * @brief Svcmd_PutTeam_f
 * @details <code>putteam \<name|slot\> \<r|b|s\></code>
 *
 * Moves a player to the given team: r = red (axis), b = blue (allies), s = spectator.
 */
static void Svcmd_PutTeam_f(void)
{
	char       name[MAX_TOKEN_CHARS];
	char       arg[MAX_TOKEN_CHARS];
	int        pids[MAX_CLIENTS];
	int        matches, i, argc;
	team_t     team;
	const char *teamStr   = NULL;
	const char *teamLabel = NULL;
	gclient_t  *cl;

	argc = trap_Argc();

	if (argc < 3)
	{
		G_Printf("Usage: putteam <name|slot> <r|b|s>\n");
		return;
	}

	// the team is always the last argument
	trap_Argv(argc - 1, arg, sizeof(arg));
	team = Svcmd_TeamForString(arg, &teamStr, &teamLabel);

	if (team == TEAM_FREE)
	{
		G_Printf("putteam: invalid team '%s', use r (red, axis), b (blue, allies) or s (spectator)\n", arg);
		return;
	}

	// the name may contain spaces, so join all the arguments between the command and the team
	name[0] = '\0';
	for (i = 1; i < argc - 1; i++)
	{
		trap_Argv(i, arg, sizeof(arg));

		if (i > 1)
		{
			Q_strcat(name, sizeof(name), " ");
		}

		Q_strcat(name, sizeof(name), arg);
	}

	matches = G_ClientNumbersFromString(name, pids);
	if (matches == 0)
	{
		G_Printf("putteam: no player matching '%s' found\n", name);
		return;
	}

	if (matches > 1)
	{
		G_Printf("putteam: more than one player matching '%s', use the slot number instead:\n", name);
		for (i = 0; i < matches; i++)
		{
			G_Printf("%2i : %s^7\n", pids[i], level.clients[pids[i]].pers.netname);
		}
		return;
	}

	cl = &level.clients[pids[0]];

	if (cl->sess.sessionTeam == team)
	{
#ifdef FEATURE_OMNIBOT
		// bot already in that team (e.g. spectator by itself): still apply the spectator lock
		if (g_entities[cl - level.clients].r.svFlags & SVF_BOT)
		{
			G_BotSpecLockSet(cl, team == TEAM_SPECTATOR ? qtrue : qfalse);
		}
#endif
		G_Printf("putteam: %s^7 is already in %s\n", cl->pers.netname, teamLabel);
		return;
	}

	Svcmd_ForceClientTeam(cl, teamStr);

	if (cl->sess.sessionTeam == team)
	{
		G_Printf("putteam: %s^7 has been moved to %s\n", cl->pers.netname, teamLabel);

#ifdef FEATURE_OMNIBOT
		// a bot put into spectator stays there (also after a map change / map_restart),
		// until it is moved to axis or allies again
		if (g_entities[cl - level.clients].r.svFlags & SVF_BOT)
		{
			G_BotSpecLockSet(cl, team == TEAM_SPECTATOR ? qtrue : qfalse);
		}
#endif
	}
	else
	{
		G_Printf("putteam: could not move %s^7 to %s\n", cl->pers.netname, teamLabel);
	}
}

/**
 * @brief Svcmd_Rename_f
 * @details <code>rename \<name|slot\> \<new name\></code>
 *
 * Renames a player or a bot. Names containing spaces have to be quoted.
 */
static void Svcmd_Rename_f(void)
{
	char      target[MAX_TOKEN_CHARS];
	char      newName[MAX_TOKEN_CHARS];
	char      userinfo[MAX_INFO_STRING];
	char      oldClientName[MAX_NETNAME];
	char      oldNetname[MAX_NETNAME];
	char      prevRenameName[MAX_NETNAME];
	char      prevRenameOrigName[MAX_NETNAME];
	int       pids[MAX_CLIENTS];
	int       matches, i, clientNum;
	gclient_t *cl;

	if (!G_Is_SV_Running())
	{
		G_Printf("Server is not running.\n");
		return;
	}

	if (trap_Argc() != 3)
	{
		G_Printf("Usage: rename <name|slot> <new name>  (use quotes for names with spaces, e.g. rename \"old name\" \"new name\")\n");
		return;
	}

	trap_Argv(1, target, sizeof(target));
	trap_Argv(2, newName, sizeof(newName));

	// check the new name here, ClientUserinfoChanged() would drop the client for an invalid one
	if (!newName[0])
	{
		G_Printf("rename: the new name must not be empty\n");
		return;
	}

	if (strlen(newName) >= MAX_NETNAME)
	{
		G_Printf("rename: the new name is too long (max. %i characters)\n", MAX_NETNAME - 1);
		return;
	}

	if (strpbrk(newName, "\\;\""))
	{
		G_Printf("rename: the new name must not contain the characters \\ ; or \"\n");
		return;
	}

	if (!g_extendedNames.integer)
	{
		for (i = 0; newName[i]; i++)
		{
			if (newName[i] < 32)
			{
				G_Printf("rename: the server does not allow extended ASCII characters in names\n");
				return;
			}
		}
	}

	matches = G_ClientNumbersFromString(target, pids);
	if (matches == 0)
	{
		G_Printf("rename: no player matching '%s' found\n", target);
		return;
	}

	if (matches > 1)
	{
		G_Printf("rename: more than one player matching '%s', use the slot number instead:\n", target);
		for (i = 0; i < matches; i++)
		{
			G_Printf("%2i : %s^7\n", pids[i], level.clients[pids[i]].pers.netname);
		}
		return;
	}

	clientNum = pids[0];
	cl        = &level.clients[clientNum];

	if (cl->pers.connected != CON_CONNECTED)
	{
		G_Printf("rename: %s^7 is not fully connected yet\n", cl->pers.netname);
		return;
	}

	trap_GetUserinfo(clientNum, userinfo, sizeof(userinfo));

	// the name the client itself sends with its userinfo (needed to keep the new name, see ClientUserinfoChanged)
	if (cl->pers.renameOrigName[0])
	{
		Q_strncpyz(oldClientName, cl->pers.renameOrigName, sizeof(oldClientName));
	}
	else
	{
		Q_strncpyz(oldClientName, Info_ValueForKey(userinfo, "name"), sizeof(oldClientName));
	}

	Q_strncpyz(oldNetname, cl->pers.netname, sizeof(oldNetname));

	// ClientUserinfoChanged() keeps a forced name as long as the incoming name equals the client's own one (renameOrigName).
	// Renaming back to that original name would be reverted to the forced name, so the forced name is cleared before
	// applying the new one. The previous state is kept to be restored if nothing changes.
	Q_strncpyz(prevRenameName, cl->pers.renameName, sizeof(prevRenameName));
	Q_strncpyz(prevRenameOrigName, cl->pers.renameOrigName, sizeof(prevRenameOrigName));
	cl->pers.renameName[0]     = '\0';
	cl->pers.renameOrigName[0] = '\0';

	Info_SetValueForKey(userinfo, "name", newName);
	trap_SetUserinfo(clientNum, userinfo);

	// updates netname, the configstring and announces the new name to everyone
	ClientUserinfoChanged(clientNum);

	// the slot may have been dropped by ClientUserinfoChanged()
	if (cl->pers.connected != CON_CONNECTED)
	{
		return;
	}

	if (!strcmp(oldNetname, cl->pers.netname))
	{
		// nothing changed, keep the forced name that was active before
		Q_strncpyz(cl->pers.renameName, prevRenameName, sizeof(cl->pers.renameName));
		Q_strncpyz(cl->pers.renameOrigName, prevRenameOrigName, sizeof(cl->pers.renameOrigName));

		G_Printf("rename: %s^7 was not renamed (the new name results in the same name)\n", oldNetname);
		return;
	}

	// the client sends its own name with every userinfo update, so the new name is only forced if it differs from that
	// name. Renaming back to the client's own name just ends the forced state (both stay empty).
	if (strcmp(newName, oldClientName))
	{
		Q_strncpyz(cl->pers.renameName, newName, sizeof(cl->pers.renameName));
		Q_strncpyz(cl->pers.renameOrigName, oldClientName, sizeof(cl->pers.renameOrigName));
	}

	G_LogPrintf("rename: client %i renamed from %s to %s\n", clientNum, oldNetname, cl->pers.netname);
	G_Printf("rename: %s^7 has been renamed to %s^7\n", oldNetname, cl->pers.netname);
}

/**
 * @brief Converts a class string to a player class
 * @param[in] str class string: s/m/e/f/c or the full class name
 * @return PC_* value or -1 if the string is not a valid class
 */
static int Svcmd_PlayerTypeForString(const char *str)
{
	if (!Q_stricmp(str, "s") || !Q_stricmp(str, "soldier"))
	{
		return PC_SOLDIER;
	}

	if (!Q_stricmp(str, "m") || !Q_stricmp(str, "medic"))
	{
		return PC_MEDIC;
	}

	if (!Q_stricmp(str, "e") || !Q_stricmp(str, "engineer"))
	{
		return PC_ENGINEER;
	}

	if (!Q_stricmp(str, "f") || !Q_stricmp(str, "fieldops") || !Q_stricmp(str, "fops"))
	{
		return PC_FIELDOPS;
	}

	if (!Q_stricmp(str, "c") || !Q_stricmp(str, "covertops") || !Q_stricmp(str, "cvops"))
	{
		return PC_COVERTOPS;
	}

	return -1;
}

/**
 * @brief Svcmd_PutClass_f
 * @details <code>putclass \<name|slot\> \<s|m|e|f|c\></code>
 *
 * Latches the class of a player, so he spawns with the new class the next time
 * he respawns. Works for players in any team (including spectators, where only
 * the latched class is stored and used when the player joins a team). The player
 * is free to change his class afterwards.
 */
static void Svcmd_PutClass_f(void)
{
	char             name[MAX_TOKEN_CHARS];
	char             arg[MAX_TOKEN_CHARS];
	int              pids[MAX_CLIENTS];
	int              matches, i, argc, playerType;
	team_t           team;
	gclient_t        *cl;
	gentity_t        *ent;
	weapon_t         w, w2;
	bg_playerclass_t *classInfo;
	static const char *classNames[] = { "Soldier", "Medic", "Engineer", "Field Ops", "Covert Ops" };

	argc = trap_Argc();

	if (argc < 3)
	{
		G_Printf("Usage: putclass <name|slot> <s|m|e|f|c>\n");
		return;
	}

	// the class is always the last argument
	trap_Argv(argc - 1, arg, sizeof(arg));
	playerType = Svcmd_PlayerTypeForString(arg);

	if (playerType < 0)
	{
		G_Printf("putclass: invalid class '%s', use s (soldier), m (medic), e (engineer), f (field ops) or c (covert ops)\n", arg);
		return;
	}

	// the name may contain spaces, so join all the arguments between the command and the class
	name[0] = '\0';
	for (i = 1; i < argc - 1; i++)
	{
		trap_Argv(i, arg, sizeof(arg));

		if (i > 1)
		{
			Q_strcat(name, sizeof(name), " ");
		}

		Q_strcat(name, sizeof(name), arg);
	}

	matches = G_ClientNumbersFromString(name, pids);
	if (matches == 0)
	{
		G_Printf("putclass: no player matching '%s' found\n", name);
		return;
	}

	if (matches > 1)
	{
		G_Printf("putclass: more than one player matching '%s', use the slot number instead:\n", name);
		for (i = 0; i < matches; i++)
		{
			G_Printf("%2i : %s^7\n", pids[i], level.clients[pids[i]].pers.netname);
		}
		return;
	}

	cl   = &level.clients[pids[0]];
	ent  = &g_entities[pids[0]];
	team = cl->sess.sessionTeam;

	if (cl->sess.playerType == playerType && cl->sess.latchPlayerType == playerType)
	{
		G_Printf("putclass: %s^7 is already %s\n", cl->pers.netname, classNames[playerType]);
		return;
	}

	// the class is applied on the next spawn (see ClientSpawn)
	cl->sess.latchPlayerType = playerType;

	// spectators have no class weapons, they are chosen when the player joins a team
	if (team == TEAM_ALLIES || team == TEAM_AXIS)
	{
		classInfo = GetPlayerClassesData(team, playerType);

		// default primary weapon of the new class ...
		w = classInfo->classPrimaryWeapons[0].weapon;

		// ... unless the latched primary weapon is also available for the new class
		for (i = 0; i < MAX_WEAPS_PER_CLASS && classInfo->classPrimaryWeapons[i].weapon; i++)
		{
			if (classInfo->classPrimaryWeapons[i].weapon == cl->sess.latchPlayerWeapon)
			{
				w = cl->sess.latchPlayerWeapon;
				break;
			}
		}

		w2 = BG_GetBestSecondaryWeapon(playerType, team, w, cl->sess.skill);

		G_SetClientWeapons(ent, w, w2, qfalse);
	}

	// send the latched class to the client
	ClientUserinfoChanged(pids[0]);

#ifdef FEATURE_OMNIBOT
	// bot scripts would choose another class / weapons again, keep them until the next spawn
	if (ent->r.svFlags & SVF_BOT)
	{
		cl->sess.botLockClass   = qtrue;
		cl->sess.botLockWeapons = qtrue;

		// a permanently locked bot remembers the new class
		if (cl->sess.botLockPersist)
		{
			G_BotLock_Save(cl);
		}
	}
#endif

	G_Printf("putclass: %s^7 will spawn as %s\n", cl->pers.netname, classNames[playerType]);
}

/**
 * @struct putWeaponAlias_t
 * @brief Maps the weapon names accepted by putweapon to the weapon of each team
 */
typedef struct
{
	const char *axisName;       ///< name used for the axis weapon
	const char *alliesName;     ///< name used for the allies weapon
	weapon_t axis;              ///< axis weapon
	weapon_t allies;            ///< allies weapon
} putWeaponAlias_t;

/**
 * @var putWeaponAliases
 * @brief Primary weapons selectable with putweapon, the first entry of a weapon is its displayed name
 */
static const putWeaponAlias_t putWeaponAliases[] =
{
	{ "mp40",         "thompson",     WP_MP40,         WP_THOMPSON        },
	{ "mp34",         "sten",         WP_MP34,         WP_STEN            },
	{ "fg42",         "fg42",         WP_FG42,         WP_FG42            },
	{ "k43",          "m1",           WP_KAR98,        WP_CARBINE         }, // rifle without scope (engineer)
	{ "k43s",         "m1s",          WP_K43,          WP_GARAND          }, // rifle with scope (covert ops)
	{ "mg42",         "browning",     WP_MOBILE_MG42,  WP_MOBILE_BROWNING },
	{ "flamethrower", "flamethrower", WP_FLAMETHROWER, WP_FLAMETHROWER    },
	{ "panzerfaust",  "bazooka",      WP_PANZERFAUST,  WP_BAZOOKA         },
	{ "mortar",       "mortar",       WP_MORTAR2,      WP_MORTAR          },
	// short names
	{ "flame",        "flame",        WP_FLAMETHROWER, WP_FLAMETHROWER    },
	{ "panzer",       "panzer",       WP_PANZERFAUST,  WP_BAZOOKA         },
	{ NULL,           NULL,           WP_NONE,         WP_NONE            }
};

/**
 * @brief Gets the weapon of the given team for a weapon name used by putweapon
 * @param[in] str  weapon name
 * @param[in] team TEAM_AXIS or TEAM_ALLIES
 * @return the weapon or WP_NONE if the name is unknown
 */
static weapon_t Svcmd_PutWeaponForString(const char *str, team_t team)
{
	const putWeaponAlias_t *alias;

	for (alias = putWeaponAliases; alias->axisName; alias++)
	{
		if (!Q_stricmp(str, alias->axisName) || !Q_stricmp(str, alias->alliesName))
		{
			return team == TEAM_AXIS ? alias->axis : alias->allies;
		}
	}

	return WP_NONE;
}

/**
 * @brief Gets the name used by putweapon for a weapon of the given team
 * @param[in] weapon
 * @param[in] team TEAM_AXIS or TEAM_ALLIES
 * @return the name or NULL if the weapon cannot be selected with putweapon
 */
static const char *Svcmd_PutWeaponNameForWeapon(weapon_t weapon, team_t team)
{
	const putWeaponAlias_t *alias;

	for (alias = putWeaponAliases; alias->axisName; alias++)
	{
		if ((team == TEAM_AXIS ? alias->axis : alias->allies) == weapon)
		{
			return team == TEAM_AXIS ? alias->axisName : alias->alliesName;
		}
	}

	return NULL;
}

/**
 * @brief Svcmd_PutWeapon_f
 * @details <code>putweapon \<name|slot\> \<weapon\></code>
 *
 * Latches the primary weapon of a player, so he spawns with it the next time he
 * respawns. The weapon must be available for the class (the latched one, so a
 * previous putclass is taken into account) and the team of the player. The same
 * name can be used for both teams, e.g. mp40 or thompson gives the SMG of the
 * team of the player. k43 / m1 is the rifle without scope (engineer), k43s / m1s the
 * rifle with scope (covert ops). The secondary weapon is chosen for the new primary weapon
 * (BG_GetBestSecondaryWeapon). The player is free to change his weapons afterwards.
 * Omni-bot scripts cannot change the weapons of a bot until its next spawn.
 */
static void Svcmd_PutWeapon_f(void)
{
	char             name[MAX_TOKEN_CHARS];
	char             arg[MAX_TOKEN_CHARS];
	char             list[MAX_STRING_CHARS];
	int              pids[MAX_CLIENTS];
	int              matches, i, argc;
	team_t           team;
	gclient_t        *cl;
	gentity_t        *ent;
	weapon_t         w, w2;
	const char       *weaponName;
	qboolean         valid = qfalse;
	bg_playerclass_t *classInfo;

	argc = trap_Argc();

	if (argc < 3)
	{
		G_Printf("Usage: putweapon <name|slot> <weapon>\n");
		return;
	}

	// the weapon is always the last argument
	trap_Argv(argc - 1, arg, sizeof(arg));

	// check that the weapon name is known (for any team) before looking for the player
	if (Svcmd_PutWeaponForString(arg, TEAM_AXIS) == WP_NONE)
	{
		G_Printf("putweapon: unknown weapon '%s', use mp40/thompson, mp34/sten, fg42, k43/m1 (no scope), k43s/m1s (scoped), mg42/browning, flamethrower, panzerfaust/bazooka or mortar\n", arg);
		return;
	}

	// the name may contain spaces, so join all the arguments between the command and the weapon
	name[0] = '\0';
	for (i = 1; i < argc - 1; i++)
	{
		char part[MAX_TOKEN_CHARS];

		trap_Argv(i, part, sizeof(part));

		if (i > 1)
		{
			Q_strcat(name, sizeof(name), " ");
		}

		Q_strcat(name, sizeof(name), part);
	}

	matches = G_ClientNumbersFromString(name, pids);
	if (matches == 0)
	{
		G_Printf("putweapon: no player matching '%s' found\n", name);
		return;
	}

	if (matches > 1)
	{
		G_Printf("putweapon: more than one player matching '%s', use the slot number instead:\n", name);
		for (i = 0; i < matches; i++)
		{
			G_Printf("%2i : %s^7\n", pids[i], level.clients[pids[i]].pers.netname);
		}
		return;
	}

	cl   = &level.clients[pids[0]];
	ent  = &g_entities[pids[0]];
	team = cl->sess.sessionTeam;

	// weapons depend on the team, use putteam first for spectators
	if (team != TEAM_ALLIES && team != TEAM_AXIS)
	{
		G_Printf("putweapon: %s^7 is not in a team\n", cl->pers.netname);
		return;
	}

	w = Svcmd_PutWeaponForString(arg, team);

	// the weapon has to be available for the class the player will spawn with
	classInfo = GetPlayerClassesData(team, cl->sess.latchPlayerType);

	for (i = 0; i < MAX_WEAPS_PER_CLASS && classInfo->classPrimaryWeapons[i].weapon; i++)
	{
		if (classInfo->classPrimaryWeapons[i].weapon == w)
		{
			valid = qtrue;
			break;
		}
	}

	if (!valid)
	{
		list[0] = '\0';

		for (i = 0; i < MAX_WEAPS_PER_CLASS && classInfo->classPrimaryWeapons[i].weapon; i++)
		{
			weaponName = Svcmd_PutWeaponNameForWeapon(classInfo->classPrimaryWeapons[i].weapon, team);

			if (!weaponName)
			{
				continue;
			}

			if (list[0])
			{
				Q_strcat(list, sizeof(list), ", ");
			}

			Q_strcat(list, sizeof(list), weaponName);
		}

		G_Printf("putweapon: '%s' is not available for the class %s^7 will spawn with, available weapons: %s\n", arg, cl->pers.netname, list);
		return;
	}

	// secondary weapon chosen like the game does for the new primary weapon, e.g. a soldier
	// with a heavy weapon gets the SMG and not the akimbo pistols (see BG_GetBestSecondaryWeapon)
	w2 = BG_GetBestSecondaryWeapon(cl->sess.latchPlayerType, team, w, cl->sess.skill);

	if (cl->sess.playerWeapon == w && cl->sess.latchPlayerWeapon == w &&
	    cl->sess.playerWeapon2 == w2 && cl->sess.latchPlayerWeapon2 == w2)
	{
		G_Printf("putweapon: %s^7 already has %s\n", cl->pers.netname, GetWeaponTableData(w)->desc);
		return;
	}

	// heavy weapon / riflenade restrictions are still enforced on spawn
	if (G_IsWeaponDisabled(ent, w))
	{
		G_Printf("putweapon: %s is currently restricted in this team, %s^7 keeps the weapon\n", GetWeaponTableData(w)->desc, cl->pers.netname);
		return;
	}

	// the weapons are applied on the next spawn (see ClientSpawn)
	G_SetClientWeapons(ent, w, w2, qfalse);

	// send the latched weapons to the client
	ClientUserinfoChanged(pids[0]);

#ifdef FEATURE_OMNIBOT
	// bot scripts would choose other weapons again, keep them until the next spawn
	if (ent->r.svFlags & SVF_BOT)
	{
		cl->sess.botLockWeapons = qtrue;

		// a permanently locked bot remembers the new weapons
		if (cl->sess.botLockPersist)
		{
			G_BotLock_Save(cl);
		}
	}
#endif

	G_Printf("putweapon: %s^7 will spawn with %s + %s\n", cl->pers.netname, GetWeaponTableData(w)->desc, GetWeaponTableData(w2)->desc);
}

/**
 * @brief Svcmd_BotLock_f
 * @details <code>botlock \<name|slot|all\> [on|off]</code>
 *
 * Locks the class and the weapons of a bot, so the Omni-bot scripts cannot change them
 * until the lock is removed with <code>botlock \<name|slot|all\> off</code>.
 * The bot keeps the class and weapons that are latched at the moment (use putclass and
 * putweapon to set them, they still work while the bot is locked). The lock is saved per
 * bot name, so it survives map changes, map_restart and re-adding the bot.
 * <code>off</code> also works for bots which are not on the server (full name or all).
 * Without on/off the state is shown.
 */
static void Svcmd_BotLock_f(void)
{
#ifdef FEATURE_OMNIBOT
	char      name[MAX_TOKEN_CHARS];
	char      arg[MAX_TOKEN_CHARS];
	int       pids[MAX_CLIENTS];
	int       matches = 0;
	int       i, argc;
	int       setLock = -1;     // -1 = only show the state
	gentity_t *ent;
	gclient_t *cl;

	argc = trap_Argc();

	if (argc < 2)
	{
		G_Printf("Usage: botlock <name|slot|all> [on|off]\n");
		return;
	}

	// optional on/off as the last argument
	if (argc >= 3)
	{
		trap_Argv(argc - 1, arg, sizeof(arg));

		if (!Q_stricmp(arg, "on"))
		{
			setLock = 1;
		}
		else if (!Q_stricmp(arg, "off"))
		{
			setLock = 0;
		}
		else
		{
			G_Printf("Usage: botlock <name|slot|all> [on|off]\n");
			return;
		}
	}

	// the name may contain spaces, so join the arguments between the command and on/off
	name[0] = '\0';
	for (i = 1; i < (setLock >= 0 ? argc - 1 : argc); i++)
	{
		trap_Argv(i, arg, sizeof(arg));

		if (i > 1)
		{
			Q_strcat(name, sizeof(name), " ");
		}

		Q_strcat(name, sizeof(name), arg);
	}

	if (!Q_stricmp(name, "all"))
	{
		// 'all off' removes the stored locks of the bots which are not on the server too
		if (setLock == 0)
		{
			G_Printf("botlock: removed %i stored lock(s)\n", G_BotLock_RemoveAll());
		}

		for (i = 0; i < level.maxclients; i++)
		{
			ent = &g_entities[i];

			if (ent->inuse && ent->client && ent->client->pers.connected == CON_CONNECTED && (ent->r.svFlags & SVF_BOT))
			{
				pids[matches++] = i;
			}
		}

		if (matches == 0)
		{
			if (setLock != 0)
			{
				G_Printf("botlock: there are no bots on the server\n");
			}
			return;
		}
	}
	else
	{
		matches = G_ClientNumbersFromString(name, pids);

		if (matches == 0)
		{
			// the bot is not on the server, remove its stored lock by name
			if (setLock == 0)
			{
				char guid[MAX_GUID_LENGTH + 1];

				Bot_MakeNameGuid(name, 0, guid, sizeof(guid));

				if (G_BotLock_Remove(guid))
				{
					G_Printf("botlock: removed the stored lock of %s^7\n", name);
					return;
				}
			}

			G_Printf("botlock: no player matching '%s' found\n", name);
			return;
		}

		if (matches > 1)
		{
			G_Printf("botlock: more than one player matching '%s', use the slot number instead:\n", name);
			for (i = 0; i < matches; i++)
			{
				G_Printf("%2i : %s^7\n", pids[i], level.clients[pids[i]].pers.netname);
			}
			return;
		}

		if (!(g_entities[pids[0]].r.svFlags & SVF_BOT))
		{
			G_Printf("botlock: %s^7 is not a bot\n", level.clients[pids[0]].pers.netname);
			return;
		}
	}

	for (i = 0; i < matches; i++)
	{
		cl = &level.clients[pids[i]];

		if (setLock >= 0)
		{
			cl->sess.botLockClass   = setLock ? qtrue : qfalse;
			cl->sess.botLockWeapons = setLock ? qtrue : qfalse;
			cl->sess.botLockPersist = setLock ? qtrue : qfalse;
			G_BotLock_Save(cl);
		}

		if (cl->sess.botLockPersist)
		{
			G_Printf("botlock: %s^7 is locked (class and weapons are kept until botlock off)\n", cl->pers.netname);
		}
		else if (cl->sess.botLockClass || cl->sess.botLockWeapons)
		{
			G_Printf("botlock: %s^7 is locked until the next spawn\n", cl->pers.netname);
		}
		else
		{
			G_Printf("botlock: %s^7 is not locked\n", cl->pers.netname);
		}
	}
#else
	G_Printf("botlock: Omni-bot support is not enabled in this build\n");
#endif
}

/**
 * @brief starts match if in tournament mode
 */
void Svcmd_StartMatch_f(void)
{
	/*  if ( !g_noTeamSwitching.integer ) {
	        trap_SendServerCommand( -1, va("print \"g_noTeamSwitching not activated.\n\""));
	        return;
	    }
	*/

	G_refAllReady_cmd(NULL);

	/*
	    if ( level.numPlayingClients <= 1 ) {
	        trap_SendServerCommand( -1, va("print \"Not enough playing clients to start match.\n\""));
	        return;
	    }

	    if ( g_gamestate.integer == GS_PLAYING ) {
	        trap_SendServerCommand( -1, va("print \"Match is already in progress.\n\""));
	        return;
	    }

	    if ( g_gamestate.integer == GS_WARMUP ) {
	        trap_SendConsoleCommand( EXEC_APPEND, va( "map_restart 0 %i\n", GS_PLAYING ) );
	    }
	*/
}

/**
 * @brief Multi-use now for both map restarts and total match resets
 * @param[in] fDoReset
 * @param[in] fDoRestart
 */
void Svcmd_ResetMatch_f(qboolean fDoReset, qboolean fDoRestart)
{
	int i;

	for (i = 0; i < level.numConnectedClients; i++)
	{
		g_entities[level.sortedClients[i]].client->pers.ready = 0;
	}

	if (fDoReset)
	{
		G_resetRoundState();
		G_resetModeState();
	}

	if (fDoRestart)
	{
		level.fResetStats = qtrue;
		trap_SendConsoleCommand(EXEC_APPEND, "stoprecord\n");
		trap_SendConsoleCommand(EXEC_APPEND, va("map_restart 0 %i\n", ((g_gamestate.integer != GS_PLAYING) ? GS_RESET : GS_WARMUP)));
	}
}

/**
 * @brief Svcmd_ResetMatch
 */
void Svcmd_ResetMatch(void)
{
	Svcmd_ResetMatch_f(qtrue, qtrue);
}

#ifdef FEATURE_XPSAVE
/**
 * @brief Svcmd_ResetXPSave_f
 * @details <code>reset_xpsave</code>: resets all persisted XP save data.
 */
void Svcmd_ResetXPSave_f(void)
{
	if (!g_xpSave.integer)
	{
		G_Printf("reset_xpsave: g_xpSave is disabled\n");
		return;
	}

	if (g_gametype.integer != GT_WOLF && g_gametype.integer != GT_WOLF_MAPVOTE)
	{
		G_Printf("reset_xpsave: only available in Objective and Mapvote gametypes\n");
		return;
	}

	if (G_XPSave_Clear() != 0)
	{
		G_Printf("reset_xpsave: failed to clear persisted XP\n");
		return;
	}

	trap_Cvar_Set("g_xpSaveResetValue", "0");

	G_Printf("reset_xpsave: all persisted XP has been reset\n");
}
#endif

/**
 * @brief swaps all clients to opposite team
 */
void Svcmd_SwapTeams_f(void)
{
	G_resetRoundState();

	if ((g_gamestate.integer == GS_INITIALIZE) ||
	    (g_gamestate.integer == GS_WARMUP) ||
	    (g_gamestate.integer == GS_RESET))
	{
		G_swapTeams();
		return;
	}

	G_resetModeState();

	trap_Cvar_Set("g_swapteams", "1");
	Svcmd_ResetMatch_f(qfalse, qtrue);
}

/**
 * @brief randomly places players on teams
 * @param[in] restart
 */
void Svcmd_ShuffleTeamsXP_f(qboolean restart)
{
	int       i;
	gentity_t *ent;

	if (restart)
	{
		G_resetRoundState();
	}

	// ensure objectives are dropped with no restart
	if (!restart)
	{
		for (i = 0; i < level.numConnectedClients; i++)
		{
			ent = g_entities + level.sortedClients[i];

			if (ent->client->ps.powerups[PW_BLUEFLAG] || ent->client->ps.powerups[PW_REDFLAG])
			{
				G_DropItems(ent);
			}
		}
	}

	G_shuffleTeamsXP();

	if ((g_gamestate.integer == GS_INITIALIZE) ||
	    (g_gamestate.integer == GS_WARMUP) ||
	    (g_gamestate.integer == GS_RESET))
	{
		return;
	}

	if (restart)
	{
		G_resetModeState();
		Svcmd_ResetMatch_f(qfalse, qtrue);
	}
}

/**
 * @brief Svcmd_ShuffleTeamsXP
 */
void Svcmd_ShuffleTeamsXP(void)
{
	Svcmd_ShuffleTeamsXP_f(qtrue);
}

/**
 * @brief Svcmd_ShuffleTeamsXPNoRestart
 */
void Svcmd_ShuffleTeamsXPNoRestart(void)
{
	Svcmd_ShuffleTeamsXP_f(qfalse);
}

#ifdef FEATURE_RATING
/**
 * @brief randomly places players on teams
 * @param[in] restart
 */
void Svcmd_ShuffleTeamsSR_f(qboolean restart)
{
	int       i;
	gentity_t *ent;

	if (restart)
	{
		G_resetRoundState();
	}

	// ensure objectives are dropped with no restart
	if (!restart)
	{
		for (i = 0; i < level.numConnectedClients; i++)
		{
			ent = g_entities + level.sortedClients[i];

			if (ent->client->ps.powerups[PW_BLUEFLAG] || ent->client->ps.powerups[PW_REDFLAG])
			{
				G_DropItems(ent);
			}
		}
	}

	G_shuffleTeamsSR();

	if ((g_gamestate.integer == GS_INITIALIZE) ||
	    (g_gamestate.integer == GS_WARMUP) ||
	    (g_gamestate.integer == GS_RESET))
	{
		return;
	}

	if (restart)
	{
		G_resetModeState();
		Svcmd_ResetMatch_f(qfalse, qtrue);
	}
}

/**
 * @brief Svcmd_ShuffleTeamsSR
 */
void Svcmd_ShuffleTeamsSR(void)
{
	Svcmd_ShuffleTeamsSR_f(qtrue);
}

/**
 * @brief Svcmd_ShuffleTeamsSRPNoRestart
 */
void Svcmd_ShuffleTeamsSRNoRestart(void)
{
	Svcmd_ShuffleTeamsSR_f(qfalse);
}
#endif

/**
 * @brief Svcmd_Campaign_f
 */
void Svcmd_Campaign_f(void)
{
	char             str[MAX_TOKEN_CHARS];
	int              i;
	g_campaignInfo_t *campaign = NULL;

	// find the campaign
	trap_Argv(1, str, sizeof(str));

	for (i = 0; i < level.campaignCount; i++)
	{
		campaign = &g_campaigns[i];

		if (campaign && !Q_stricmp(campaign->shortname, str))
		{
			break;
		}
	}

	if (i == level.campaignCount || !campaign || !(campaign->typeBits & (1 << GT_WOLF)))
	{
		G_Printf("Can't find campaign '%s'\n", str);
		return;
	}

	trap_Cvar_Set("g_currentCampaign", campaign->shortname);
	trap_Cvar_Set("g_currentCampaignMap", "0");

	level.newCampaign = qtrue;

	// we got a campaign, start it
	trap_Cvar_Set("g_gametype", va("%i", GT_WOLF_CAMPAIGN));

	trap_SendConsoleCommand(EXEC_APPEND, va("map %s\n", campaign->mapnames[0]));
}

/**
 * @brief Svcmd_ListCampaigns_f
 */
void Svcmd_ListCampaigns_f(void)
{
	int i, mpCampaigns = 0;

	for (i = 0; i < level.campaignCount; i++)
	{
		if (g_campaigns[i].typeBits & (1 << GT_WOLF))
		{
			mpCampaigns++;
		}
	}

	if (mpCampaigns)
	{
		G_Printf("%i campaigns found:\n", mpCampaigns);
	}
	else
	{
		G_Printf("No campaigns found\n");
		return;
	}

	for (i = 0; i < level.campaignCount; i++)
	{
		if (g_campaigns[i].typeBits & (1 << GT_WOLF))
		{
			G_Printf(" %s\n", g_campaigns[i].shortname);
		}
	}
}

// modified from maddoc sp func
extern void ReviveEntity(gentity_t *ent, gentity_t *traceEnt);

/**
 * @brief Svcmd_RevivePlayer
 * @param[in] name
 */
void Svcmd_RevivePlayer(void)
{
	char      name[MAX_NAME_LENGTH];
	int       cnum;
	gentity_t *player;

	trap_Argv(1, name, sizeof(name));

	if (!*name)
	{
		G_Printf("usage: revive <clientname>\n");
		return;
	}

	if (!g_cheats.integer)
	{
		G_Printf("Cheats are not enabled on this server.\n");
		return;
	}

	cnum = G_ClientNumberFromString(NULL, name);

	if (cnum == -1)
	{
		return;
	}

	player = &g_entities[cnum];

	G_DropItems(player); // otherwise flag will be lost for good
	ReviveEntity(player, player);
}

/**
 * @brief Gib command - based on shrubbot
 */
static void Svcmd_Gib(void)
{
	int       cnum;
	char      name[MAX_NAME_LENGTH];
	gentity_t *vic;
	qboolean  doAll = qfalse;

	// ignore in intermission
	if (level.intermissiontime)
	{
		G_Printf("Gib command not allowed during intermission.\n");
		return;
	}

	if (trap_Argc() < 2)
	{
		doAll = qtrue;
	}

	trap_Argv(1, name, sizeof(name));

	if (!Q_stricmp(name, "-1") || doAll)
	{
		int it, count = 0;

		for (it = 0; it < level.numConnectedClients; it++)
		{
			vic = g_entities + level.sortedClients[it];
			if (!(vic->client->sess.sessionTeam == TEAM_AXIS ||
			      vic->client->sess.sessionTeam == TEAM_ALLIES))
			{
				continue;
			}
			G_Damage(vic, NULL, NULL, NULL, NULL, GIB_DAMAGE(vic->health), 0, MOD_UNKNOWN);
			count++;
		}

		if (count > 0)
		{
			CPx(-1, va("cp \"^3%d^7 players gibbed.\"", count));
		}
		else
		{
			G_Printf("There is no player to gib.\n");
		}
		return;
	}

	cnum = G_ClientNumberFromString(NULL, name);

	if (cnum == -1)
	{
		return;
	}

	vic = &g_entities[cnum];

	if (!(vic->client->sess.sessionTeam == TEAM_AXIS ||
	      vic->client->sess.sessionTeam == TEAM_ALLIES))
	{
		G_Printf("Player must be on a team to be gibbed.\n");
		return;
	}

	G_Damage(vic, NULL, NULL, NULL, NULL, GIB_DAMAGE(vic->health), 0, MOD_UNKNOWN);

	CPx(-1, va("cp \"^7%s^7 was gibbed.\"", vic->client->pers.netname));

	return;
}

/**
 * @brief kill command - kills players
 */
static void Svcmd_Die(void)
{
	int       cnum;
	char      name[MAX_NAME_LENGTH];
	gentity_t *vic;
	qboolean  doAll = qfalse;

	// FIXME: usage
	//        add reason?

	// ignore in intermission
	if (level.intermissiontime)
	{
		G_Printf("Die command not allowed during intermission.\n");
		return;
	}

	if (trap_Argc() < 2)
	{
		doAll = qtrue;
	}

	trap_Argv(1, name, sizeof(name));

	if (!Q_stricmp(name, "-1") || doAll)
	{
		int it, count = 0;

		for (it = 0; it < level.numConnectedClients; it++)
		{
			vic = g_entities + level.sortedClients[it];
			if (!(vic->client->sess.sessionTeam == TEAM_AXIS ||
			      vic->client->sess.sessionTeam == TEAM_ALLIES))
			{
				continue;
			}
			G_Damage(vic, NULL, NULL, NULL, NULL, vic->health, 0, MOD_UNKNOWN);
			count++;
		}

		if (count > 0)
		{
			CPx(-1, va("cp \"^3%d^7 players died.\"", count));
		}
		else
		{
			G_Printf("There is no player to die.\n");
		}

		return;
	}

	cnum = G_ClientNumberFromString(NULL, name);

	if (cnum == -1)
	{
		return;
	}

	vic = &g_entities[cnum];

	if (!(vic->client->sess.sessionTeam == TEAM_AXIS ||
	      vic->client->sess.sessionTeam == TEAM_ALLIES))
	{
		G_Printf("Player must be on a team to die.\n");
		return;
	}

	G_Damage(vic, NULL, NULL, NULL, NULL, vic->health, 0, MOD_UNKNOWN);

	CPx(-1, va("cp \"^7%s^7 died.\"", vic->client->pers.netname));

	return;
}

#ifdef ETLEGACY_DEBUG
extern animStringItem_t animEventTypesStr[];

/**
 * @brief Test anim events
 *
 * @note Script anim events are not first person view set cg_thirdperson 1
 */
static void Svcmd_PlayerAnimEvent(void)
{
	int       cnum;
	char      name[MAX_NAME_LENGTH], anim[3];
	gentity_t *vic;
	qboolean  doAll = qfalse;

	// ignore in intermission
	if (level.intermissiontime)
	{
		G_Printf("ae command not allowed during intermission.\n");
		return;
	}

	if (trap_Argc() < 2)
	{
		doAll = qtrue;
	}

	trap_Argv(1, name, sizeof(name));
	trap_Argv(2, anim, sizeof(anim));

	if (!Q_stricmp(name, "-1") || doAll)
	{
		int it, count = 0;

		for (it = 0; it < level.numConnectedClients; it++)
		{
			vic = g_entities + level.sortedClients[it];
			if (!(vic->client->sess.sessionTeam == TEAM_AXIS ||
			      vic->client->sess.sessionTeam == TEAM_ALLIES))
			{
				continue;
			}
			BG_AnimScriptEvent(&vic->client->ps, vic->client->pers.character->animModelInfo, (scriptAnimEventTypes_t)(atoi(anim)), qfalse);
			count++;
		}

		if (count > 0)
		{
			CPx(-1, (va("cp \"^3%d^7 anim event %s.\"", count, animEventTypesStr[atoi(anim)].string)));
		}
		else
		{
			G_Printf("There is no player for ae command.\n");
		}

		return;
	}

	cnum = G_ClientNumberFromString(NULL, name);

	if (cnum == -1)
	{
		return;
	}

	vic = &g_entities[cnum];

	if (!(vic->client->sess.sessionTeam == TEAM_AXIS ||
	      vic->client->sess.sessionTeam == TEAM_ALLIES))
	{
		G_Printf("Player must be on a team for ae command.\n");
		return;
	}

	BG_AnimScriptEvent(&vic->client->ps, vic->client->pers.character->animModelInfo, (scriptAnimEventTypes_t)(atoi(anim)), qfalse);

	CPx(-1, (va("cp \"^7%s^7 anim event %s.\"", vic->client->pers.netname, animEventTypesStr[atoi(anim)].string)));

	return;
}
#endif

/**
 * @brief freeze command - freezes players
 */
static void Svcmd_Freeze(void)
{
	int       cnum;
	char      name[MAX_NAME_LENGTH];
	gentity_t *vic;
	qboolean  doAll = qfalse;

	// FIXME: usage
	//        make all outputs nice - cp with icon?
	//        reason?

	// ignore in intermission
	if (level.intermissiontime)
	{
		G_Printf("Freeze command not allowed during intermission.\n");
		return;
	}

	if (trap_Argc() < 2)
	{
		doAll = qtrue;
	}

	trap_Argv(1, name, sizeof(name));

	if (!Q_stricmp(name, "-1") || doAll)
	{
		int it, count = 0;

		for (it = 0; it < level.numConnectedClients; it++)
		{
			vic = g_entities + level.sortedClients[it];
			if (!(vic->client->sess.sessionTeam == TEAM_AXIS ||
			      vic->client->sess.sessionTeam == TEAM_ALLIES))
			{
				continue;
			}

			// only freeze & count not frozen players :)
			if (vic->client->freezed == qtrue)
			{
				continue;
			}

			vic->client->freezed = qtrue;
			vic->takedamage      = qfalse;
			count++;
		}

		if (count > 0)
		{
			CPx(-1, va("cp \"^3%d^7 players are frozen.\"", count));
		}
		else
		{
			G_Printf("No players in team or they are already frozen.\n");
		}

		return;
	}

	cnum = G_ClientNumberFromString(NULL, name);

	if (cnum == -1)
	{
		return;
	}

	vic = &g_entities[cnum];

	if (!(vic->client->sess.sessionTeam == TEAM_AXIS || vic->client->sess.sessionTeam == TEAM_ALLIES))
	{
		G_Printf("Player must be on a team to be frozen.\n");
		return;
	}

	vic->client->freezed = qtrue;
	vic->takedamage      = qfalse;

	CPx(-1, va("cp \"^7%s^7 is frozen.\"", vic->client->pers.netname));

	return;
}

/**
 * @brief unfreeze command - unfreezes players
 */
static void Svcmd_Unfreeze(void)
{
	int       cnum;
	char      name[MAX_NAME_LENGTH];
	gentity_t *vic;
	qboolean  doAll = qfalse;

	// FIXME: usage
	//        make all outputs nice - cp with icon?
	//        reason?

	if (trap_Argc() < 2)
	{
		doAll = qtrue;
	}

	trap_Argv(1, name, sizeof(name));

	if (!Q_stricmp(name, "-1") || doAll)
	{
		int it, count = 0;

		for (it = 0; it < level.numConnectedClients; it++)
		{
			vic = g_entities + level.sortedClients[it];
			if (!(vic->client->sess.sessionTeam == TEAM_AXIS ||
			      vic->client->sess.sessionTeam == TEAM_ALLIES))
			{
				continue;
			}

			// only unfreeze & count not frozen players :)
			if (vic->client->freezed == qfalse)
			{
				continue;
			}

			vic->client->freezed = qfalse;
			vic->takedamage      = qtrue;
			count++;
		}

		if (count > 0)
		{
			CPx(-1, va("cp \"^3%d^7 players are unfrozen.\"", count));
		}
		else
		{
			G_Printf("No players in team or they are already unfrozen.\n");
		}

		return;
	}

	cnum = G_ClientNumberFromString(NULL, name);

	if (cnum == -1)
	{
		return;
	}

	vic = &g_entities[cnum];

	if (!(vic->client->sess.sessionTeam == TEAM_AXIS ||
	      vic->client->sess.sessionTeam == TEAM_ALLIES))
	{
		G_Printf("Player must be on a team to be unfrozen.\n");
		return;
	}

	vic->client->freezed = qfalse;
	vic->takedamage      = qtrue;

	CPx(-1, va("cp \"^7%s^7 is unfrozen.\"", vic->client->pers.netname));

	return;
}

/**
 * @brief burn command - burns players
 */
static void Svcmd_Burn(void)
{
	int       cnum;
	char      name[MAX_NAME_LENGTH];
	gentity_t *vic;
	qboolean  doAll = qfalse;

	// FIXME: usage
	//        make all outputs nice - cp with icon?
	//        reason?

	// ignore in intermission
	if (level.intermissiontime)
	{
		G_Printf("Burn command not allowed during intermission.\n");
		return;
	}

	if (trap_Argc() < 2)
	{
		doAll = qtrue;
	}

	trap_Argv(1, name, sizeof(name));

	// for all players
	if (!Q_stricmp(name, "-1") || doAll)
	{
		int it, count = 0;

		for (it = 0; it < level.numConnectedClients; it++)
		{
			vic = g_entities + level.sortedClients[it];
			if (!(vic->client->sess.sessionTeam == TEAM_AXIS ||
			      vic->client->sess.sessionTeam == TEAM_ALLIES))
			{
				continue;
			}

			// FIXME: add mod param? mod_unknown instead of flamer
			G_BurnMeGood(vic, vic, NULL, qtrue);
			count++;
		}

		if (count > 0)
		{
			CPx(-1, va("cp \"^3%d^7 players burned.\"", count));
		}
		else
		{
			G_Printf("No players in team or they are already burned.\n");
		}

		return;
	}

	// for a specific player
	cnum = G_ClientNumberFromString(NULL, name);

	if (cnum == -1)
	{
		return;
	}

	vic = &g_entities[cnum];

	if (!(vic->client->sess.sessionTeam == TEAM_AXIS || vic->client->sess.sessionTeam == TEAM_ALLIES))
	{
		G_Printf("Player must be on a team to be burned.\n");
		return;
	}

	// FIXME: add mod param? mod_unknown instead of flamer
	G_BurnMeGood(vic, vic, NULL, qtrue);

	CPx(-1, va("cp \"^7%s^7 is burned.\"", vic->client->pers.netname));
}

/**
 * @brief G_Pip
 * @param[in] vic
 *
 * @todo FIXME: beside the pip command EV_SPARKS and EV_SPARKS_ELECTRIC
 * aren't used for real ... we may delete these events
 * EV_SPARKS_ELECTRIC doesn't seem to work anyway
 */
static void G_Pip(gentity_t *vic)
{
	gentity_t *pip;

	pip = G_TempEntity(vic->r.currentOrigin, EV_SPARKS);

	VectorCopy(vic->r.currentOrigin, pip->s.origin);
	VectorCopy(vic->r.currentAngles, pip->s.angles);
	pip->s.origin[2] -= 6;
	pip->s.density    = 5000;
	pip->s.frame      = 6000;
	pip->s.angles2[0] = 18;
	pip->s.angles2[1] = 18;
	pip->s.angles2[2] = .5;
}

/**
 * @brief pip command - pips players
 */
static void Svcmd_Pip(void)
{
	int       cnum;
	char      name[MAX_NAME_LENGTH];
	gentity_t *vic;
	qboolean  doAll = qfalse;

	// FIXME: usage
	//        make all outputs nice - cp with icon?
	//        reason?

	// ignore in intermission
	if (level.intermissiontime)
	{
		G_Printf("Pip command not allowed during intermission.\n");
		return;
	}

	if (trap_Argc() < 2)
	{
		doAll = qtrue;
	}

	trap_Argv(1, name, sizeof(name));

	if (!Q_stricmp(name, "-1") || doAll)
	{
		int it, count = 0;

		for (it = 0; it < level.numConnectedClients; it++)
		{
			vic = g_entities + level.sortedClients[it];
			if (!(vic->client->sess.sessionTeam == TEAM_AXIS ||
			      vic->client->sess.sessionTeam == TEAM_ALLIES))
			{
				continue;
			}

			G_Pip(vic);
			count++;
		}

		if (count > 0)
		{
			CPx(-1, va("cp \"^3%d^7 players pipped.\"", count));
		}
		else
		{
			G_Printf("No players in team or they are already pipped.\n");
		}

		return;
	}

	cnum = G_ClientNumberFromString(NULL, name);

	if (cnum == -1)
	{
		return;
	}

	vic = &g_entities[cnum];

	if (!(vic->client->sess.sessionTeam == TEAM_AXIS || vic->client->sess.sessionTeam == TEAM_ALLIES))
	{
		G_Printf("Player must be on a team to be pipped.\n");
		return;
	}

	G_Pip(vic);

	CPx(-1, va("cp \"^7%s^7 is pipped.\"", vic->client->pers.netname));

	return;
}

/**
 * @brief Svcmd_Fling
 */
static void Svcmd_Fling(void) // 0 = fling, 1 = throw, 2 = launch
{
	int       cnum;
	char      name[MAX_NAME_LENGTH];
	char      fling[9], pastTense[9];
	gentity_t *vic;
	qboolean  doAll     = qfalse;
	int       flingType = 1;

	// ignore in intermission
	if (level.intermissiontime)
	{
		G_Printf("Throw command not allowed during intermission.\n");
		return;
	}

	if (trap_Argc() > 3)
	{
		G_Printf("usage: <clientname> 0 = fling | 1 = throw | 2 = launch.");
		return;
	}

	if (trap_Argc() < 2)
	{
		doAll = qtrue;
		Q_strncpyz(fling, "throw", sizeof(fling));
		Q_strncpyz(pastTense, "thrown", sizeof(pastTense));
	}
	else
	{
		trap_Argv(2, name, sizeof(name));

		if (*name)
		{
			flingType = Q_atoi(name);
		}

		switch (flingType)
		{
		case 0:
			Q_strncpyz(fling, "fling", sizeof(fling));
			Q_strncpyz(pastTense, "flung", sizeof(pastTense));
			break;
		case 1:
			Q_strncpyz(fling, "throw", sizeof(fling));
			Q_strncpyz(pastTense, "thrown", sizeof(pastTense));
			break;
		case 2:
			Q_strncpyz(fling, "launch", sizeof(fling));
			Q_strncpyz(pastTense, "launched", sizeof(pastTense));
			break;
		default:
			return;
		}
	}

	trap_Argv(1, name, sizeof(name));

	if (!Q_stricmp(name, "-1") || doAll)
	{
		int i, count = 0;

		for (i = 0; i < level.numConnectedClients; i++)
		{
			vic = g_entities + level.sortedClients[i];

			if (!(vic->client->sess.sessionTeam == TEAM_AXIS ||
			      vic->client->sess.sessionTeam == TEAM_ALLIES))
			{
				continue;
			}

			count += G_FlingClient(vic, flingType);
		}

		if (count > 0)
		{
			CPx(-1, va("cp \"^3%d^7 players %s.\"", count, pastTense));
		}
		else
		{
			G_Printf("No players in team or they are already %s.\n", pastTense);
		}

		return;
	}

	cnum = G_ClientNumberFromString(NULL, name);

	if (cnum == -1)
	{
		return;
	}

	vic = &g_entities[cnum];

	if (!(vic->client->sess.sessionTeam == TEAM_AXIS || vic->client->sess.sessionTeam == TEAM_ALLIES))
	{
		G_Printf("Player must be on a team to be %s.\n", pastTense);
		return;
	}

	if (G_FlingClient(vic, flingType))
	{
		CPx(-1, va("cp \"^7%s^7 was %s.\"", vic->client->pers.netname, pastTense));
	}

	return;
}

///> change into qfalse if you want to use the qagame banning system
///> which makes it possible to unban IP addresses
#define USE_ENGINE_BANLIST qtrue

/**
 * @brief kick a user off of the server
 */
static void Svcmd_Kick_f(void)
{
	gclient_t *cl;
	int       timeout;
	char      sTimeout[MAX_TOKEN_CHARS];
	char      name[MAX_NAME_LENGTH];
	int       cnum;
	qboolean  isKickAll = qfalse;

	// make sure server is running
	if (!G_Is_SV_Running())
	{
		G_Printf("Server is not running.\n");
		return;
	}

	if (trap_Argc() < 2 || trap_Argc() > 3)
	{
		G_Printf("Usage: kick <player name|slot|all> [timeout]\n");
		return;
	}

	trap_Argv(1, name, sizeof(name));

	// "all" has to be checked before the name lookup: G_ClientNumberFromString() matches partial names,
	// so a single player/bot with "all" in its name would be taken as the only target of "kick all"
	if (!Q_stricmp(name, "all"))
	{
		isKickAll = qtrue;
		cl        = NULL;
	}
	else
	{
		cnum = G_ClientNumberFromString(NULL, name);
		cl   = (cnum == -1 ? NULL : &level.clients[cnum]);
	}

	if (trap_Argc() == 3)
	{
		trap_Argv(2, sTimeout, sizeof(sTimeout));
		timeout = Q_atoi(sTimeout);
	}
	else
	{
		timeout = 300;
	}

	if (!cl)
	{
		if (isKickAll)
		{
			int      i;
			int      clientTimeout;
			int      numBots    = 0;
			int      numPlayers = 0;
			qboolean isBot;

			// go through all the slots, level.numConnectedClients changes while clients are dropped
			for (i = 0, cl = level.clients; i < level.maxclients; i++, cl++)
			{
				if (cl->pers.connected == CON_DISCONNECTED)
				{
					continue;
				}

				// the demo stats bot is not a real bot and is handled by the demo recording itself
				if (level.demoClientBotNum && i == level.demoClientBotNum)
				{
					continue;
				}

				isBot         = (g_entities[i].r.svFlags & SVF_BOT) ? qtrue : qfalse;
				clientTimeout = timeout;

				// dont kick the host / local players ... but bots are flagged as localclients (g_protect), so kick them too
				// note: with g_protect LOCALHOST_REF only bots are flagged as localclients, so check the ip of the player too
				if (!isBot && (cl->pers.localClient || !strcmp(cl->pers.client_ip, "localhost")))
				{
					continue;
				}

				if (isBot)
				{
					numBots++;
#ifdef FEATURE_OMNIBOT
					// a kicked bot is no longer kept in spectator (putteam <bot> s)
					G_BotSpecLockSet(cl, qfalse);
#endif
				}
				else
				{
					numPlayers++;
				}

				if (clientTimeout != -1)
				{
					// use engine banning system, mods may choose to use their own banlist
					if (USE_ENGINE_BANLIST)
					{
						// kick but dont ban bots, they arent that lame
						if (isBot)
						{
							clientTimeout = 0;
						}

						trap_DropClient(i, "player kicked", clientTimeout);
					}
					else
					{
						char *ip;
						char userinfo[MAX_INFO_STRING];

						// get the ip before the client is dropped
						trap_GetUserinfo(i, userinfo, sizeof(userinfo));
						ip = Info_ValueForKey(userinfo, "ip");

						trap_DropClient(i, "player kicked", 0);

						// kick but dont ban bots, they arent that lame
						if (!isBot)
						{
							AddIPBan(ip);
						}
					}
				}
				else
				{
					trap_DropClient(i, "player kicked", 0);
				}
			}

			G_Printf("kick all: %i bot(s) and %i player(s) kicked\n", numBots, numPlayers);
		}

		return;
	}
	else
	{
		// dont kick localclients ... but bots are flagged as localclients (g_protect), so allow them
		if (cl->pers.localClient && !(g_entities[cl - level.clients].r.svFlags & SVF_BOT))
		{
			G_Printf("Cannot kick host player\n");
			return;
		}

#ifdef FEATURE_OMNIBOT
		// a kicked bot is no longer kept in spectator (putteam <bot> s)
		if (g_entities[cl - level.clients].r.svFlags & SVF_BOT)
		{
			G_BotSpecLockSet(cl, qfalse);
		}
#endif

		if (timeout != -1)
		{
			// use engine banning system, mods may choose to use their own banlist
			if (USE_ENGINE_BANLIST)
			{
				// kick but dont ban bots, they arent that lame
				if ((g_entities[cl - level.clients].r.svFlags & SVF_BOT))
				{
					timeout = 0;
				}
				trap_DropClient(cl - level.clients, "player kicked", timeout);
			}
			else
			{
				trap_DropClient(cl - level.clients, "player kicked", 0);

				// kick but dont ban bots, they arent that lame
				if (!(g_entities[cl - level.clients].r.svFlags & SVF_BOT))
				{
					char *ip;
					char userinfo[MAX_INFO_STRING];

					trap_GetUserinfo(cl - level.clients, userinfo, sizeof(userinfo));
					ip = Info_ValueForKey(userinfo, "ip");
					AddIPBan(ip);
				}
			}
		}
		else
		{
			trap_DropClient(cl - level.clients, "player kicked", 0);
		}
	}
}

/**
 * @brief Svcmd_CP_f
 */
void Svcmd_CP_f(void)
{
	trap_SendServerCommand(-1, va("cp \"%s\"", Q_AddCR(ConcatArgs(1))));
}

/**
 * @brief G_UpdateSvCvars
 */
void G_UpdateSvCvars(void)
{
	char cs[MAX_INFO_STRING];
	int  i;

	cs[0] = '\0';

	for (i = 0; i < level.svCvarsCount; i++)
	{
		if (level.svCvars[i].Val2[0] == 0) // don't send a space char when not set
		{
			Info_SetValueForKey(cs, va("V%i", i),
			                    va("%i %s %s", level.svCvars[i].mode, level.svCvars[i].cvarName, level.svCvars[i].Val1));
		}
		else
		{
			Info_SetValueForKey(cs, va("V%i", i),
			                    va("%i %s %s %s", level.svCvars[i].mode, level.svCvars[i].cvarName, level.svCvars[i].Val1, level.svCvars[i].Val2));
		}
	}

	Info_SetValueForKey(cs, "N", va("%i", level.svCvarsCount));

	// FIXME: print a warning when this configstring has nearly reached MAX_INFO_STRING size and don't set it if greater
	trap_SetConfigstring(CS_SVCVAR, cs);
}

/**
 * @brief CC_cvarempty
 */
void CC_cvarempty(void)
{
	Com_Memset(level.svCvars, 0, sizeof(level.svCvars));
	level.svCvarsCount = 0;
	G_UpdateSvCvars();
}

/**
 * @brief Forces client cvar to a specific value
 */
void CC_svcvar(void)
{
	char cvarName[MAX_CVAR_VALUE_STRING];
	char mode[16];
	char cvarValue1[MAX_CVAR_VALUE_STRING];
	char cvarValue2[MAX_CVAR_VALUE_STRING];
	int  i;
	int  index = level.svCvarsCount;
	char *p;

	if (trap_Argc() <= 3)
	{
		G_Printf("usage: sv_cvar <cvar name> <mode> <value1> <value2>\nexamples: sv_cvar cg_hitsounds EQ 1\n          sv_cvar cl_maxpackets IN 60 125\n");
		return;
	}
	trap_Argv(1, cvarName, sizeof(cvarName));
	trap_Argv(2, mode, sizeof(mode));
	trap_Argv(3, cvarValue1, sizeof(cvarValue1));

	for (p = cvarName; *p != '\0'; ++p)
	{
		*p = tolower(*p);
	}

	if (trap_Argc() == 5)
	{
		trap_Argv(4, cvarValue2, sizeof(cvarValue2));
	}
	else
	{
		cvarValue2[0] = '\0';
	}

	// is this cvar already in the array?.. (maybe they have a double entry)
	for (i = 0; i < level.svCvarsCount; i++)
	{
		if (!Q_stricmp(cvarName, level.svCvars[i].cvarName))
		{
			index = i;
		}
	}

	if (index >= MAX_SVCVARS)
	{
		G_Printf("sv_cvar: MAX_SVCVARS hit\n");
		return;
	}

	if (!Q_stricmp(mode, "EQ") || !Q_stricmp(mode, "EQUAL"))
	{
		level.svCvars[index].mode = SVC_EQUAL;
	}
	else if (!Q_stricmp(mode, "G") || !Q_stricmp(mode, "GREATER"))
	{
		level.svCvars[index].mode = SVC_GREATER;
	}
	else if (!Q_stricmp(mode, "GE") || !Q_stricmp(mode, "GREATEREQUAL"))
	{
		level.svCvars[index].mode = SVC_GREATEREQUAL;
	}
	else if (!Q_stricmp(mode, "L") || !Q_stricmp(mode, "LOWER"))
	{
		level.svCvars[index].mode = SVC_LOWER;
	}
	else if (!Q_stricmp(mode, "LE") || !Q_stricmp(mode, "LOWEREQUAL"))
	{
		level.svCvars[index].mode = SVC_LOWEREQUAL;
	}
	else if (!Q_stricmp(mode, "IN") || !Q_stricmp(mode, "INSIDE"))
	{
		level.svCvars[index].mode = SVC_INSIDE;
	}
	else if (!Q_stricmp(mode, "OUT") || !Q_stricmp(mode, "OUTSIDE"))
	{
		level.svCvars[index].mode = SVC_OUTSIDE;
	}
	else if (!Q_stricmp(mode, "INC") || !Q_stricmp(mode, "INCLUDE"))
	{
		level.svCvars[index].mode = SVC_INCLUDE;
	}
	else if (!Q_stricmp(mode, "EXC") || !Q_stricmp(mode, "EXCLUDE"))
	{
		level.svCvars[index].mode = SVC_EXCLUDE;
	}
	else if (!Q_stricmp(mode, "WB") || !Q_stricmp(mode, "WITHBITS"))
	{
		level.svCvars[index].mode = SVC_WITHBITS;
	}
	else if (!Q_stricmp(mode, "WOB") || !Q_stricmp(mode, "WITHOUTBITS"))
	{
		level.svCvars[index].mode = SVC_WITHOUTBITS;
	}
	else
	{
		G_Printf("sv_cvar: invalid mode\n");
		return;
	}

	if (trap_Argc() == 5)
	{
		Q_strncpyz(level.svCvars[index].Val2, cvarValue2, sizeof(level.svCvars[0].Val2));
	}
	else
	{
		Q_strncpyz(level.svCvars[index].Val2, "", sizeof(level.svCvars[0].Val2));
	}

	Q_strncpyz(level.svCvars[index].cvarName, cvarName, sizeof(level.svCvars[0].cvarName));
	Q_strncpyz(level.svCvars[index].Val1, cvarValue1, sizeof(level.svCvars[0].Val1));

	// cvar wasn't yet in the array?
	if (index >= level.svCvarsCount)
	{
		level.svCvarsCount++;
	}

	G_UpdateSvCvars();
}

char *ConcatArgs(int start);

/**
 * @brief CC_loadconfig
 */
void CC_loadconfig(void)
{
	char scriptName[MAX_QPATH];

	if (trap_Argc() != 2)
	{
		G_Printf("usage: loadConfig <config name>\n");
		return;
	}

	trap_Argv(1, scriptName, sizeof(scriptName));

	trap_SetConfigstring(CS_CONFIGNAME, "");
	Com_Memset(&level.config, 0, sizeof(config_t));
	G_configSet(scriptName);
}

/**
 * @brief Svcmd_CSInfo_f
 */
void Svcmd_CSInfo_f(void)
{
	int      i = 0, j;
	char     cs[BIG_INFO_STRING];
	char     cspart[MAX_TOKEN_CHARS];
	char     valuestr[MAX_TOKEN_CHARS];
	int      value       = -1;
	int      size        = 0;
	int      total       = 0;
	char     *str        = NULL;
	qboolean arg1        = (trap_Argc() > 1) ? qtrue : qfalse;
	qboolean arg1numeric = qtrue;

	valuestr[0] = 0;
	if (arg1)
	{
		trap_Argv(1, valuestr, sizeof(valuestr));
		for (i = 0; i < strlen(valuestr); i++)
		{
			if (valuestr[i] < '0' || valuestr[i] > '9')
			{
				arg1numeric = qfalse;
				break;
			}
		}
		if (arg1numeric)
		{
			value = Q_atoi(valuestr);
			if (value >= MAX_CONFIGSTRINGS)
			{
				value = -1;
			}
		}
	}
	else
	{
		G_Printf("Help:\n'csinfo <CS No.>' will print the content of given string\n'csinfo *' will print all strings & content.\n\n");
	}

	G_Printf("CS   Length   Type\n--------------------------------------------\n");
	for (i = 0; i < MAX_CONFIGSTRINGS; i++)
	{
		trap_GetConfigstring(i, cs, sizeof(cs));
		size   = (int) strlen(cs);
		total += size;
		if (size == 0)
		{
			continue;
		}

		switch (i)
		{
		case CS_SERVERINFO:
			str = "CS_SERVERINFO";
			break;
		case CS_SYSTEMINFO:
			str = "CS_SYSTEMINFO";
			break;
		case CS_MUSIC:
			str = "CS_MUSIC";
			break;
		case CS_MESSAGE:
			str = "CS_MESSAGE";
			break;
		case CS_MOTD:
			str = "CS_MOTD";
			break;
		case CS_MUSIC_QUEUE:
			str = "CS_MUSIC_QUEUE";
			break;
		case CS_WARMUP:
			str = "CS_WARMUP";
			break;
		case CS_VOTE_STRING:
			str = "CS_VOTE_STRING";
			break;
		case CS_VOTE_YES:
			str = "CS_VOTE_YES";
			break;
		case CS_VOTE_NO:
			str = "CS_VOTE_NO";
			break;
		case CS_GAME_VERSION:
			str = "CS_GAME_VERSION";
			break;
		case CS_LEVEL_START_TIME:
			str = "CS_LEVEL_START_TIME";
			break;
		case CS_INTERMISSION:
			str = "CS_INTERMISSION";
			break;
		case CS_MULTI_INFO:
			str = "CS_MULTI_INFO";
			break;
		case CS_MULTI_MAPWINNER:
			str = "CS_MULTI_MAPWINNER";
			break;
		case CS_MULTI_OBJECTIVE:
			str = "CS_MULTI_OBJECTIVE";
			break;
		case CS_SCREENFADE:
			str = "CS_SCREENFADE";
			break;
		case CS_FOGVARS:
			str = "CS_FOGVARS";
			break;
		case CS_SKYBOXORG:
			str = "CS_SKYBOXORG";
			break;
		case CS_TARGETEFFECT:
			str = "CS_TARGETEFFECT";
			break;
		case CS_WOLFINFO:
			str = "CS_WOLFINFO";
			break;
		case CS_FIRSTBLOOD:
			str = "CS_FIRSTBLOOD";
			break;
		case CS_ROUNDSCORES1:
			str = "CS_ROUNDSCORES1";
			break;
		case CS_ROUNDSCORES2:
			str = "CS_ROUNDSCORES2";
			break;
		case CS_MAIN_AXIS_OBJECTIVE:
			str = "CS_MAIN_AXIS_OBJECTIVE";
			break;
		case  CS_MAIN_ALLIES_OBJECTIVE:
			str = "CS_MAIN_ALLIES_OBJECTIVE";
			break;
		case CS_SCRIPT_MOVER_NAMES:
			str = "CS_SCRIPT_MOVER_NAMES";
			break;
		case CS_CONSTRUCTION_NAMES:
			str = "CS_CONSTRUCTION_NAMES";
			break;
		case CS_VERSIONINFO:
			str = "CS_VERSIONINFO";
			break;
		case CS_REINFSEEDS:
			str = "CS_REINFSEEDS";
			break;
		case CS_SERVERTOGGLES:
			str = "CS_SERVERTOGGLES";
			break;
		case CS_GLOBALFOGVARS:
			str = "CS_GLOBALFOGVARS";
			break;
		case CS_AXIS_MAPS_XP:
			str = "CS_AXIS_MAPS_XP";
			break;
		case CS_ALLIED_MAPS_XP:
			str = "CS_ALLIED_MAPS_XP";
			break;
		case CS_INTERMISSION_START_TIME:
			str = "CS_INTERMISSION_START_TIME";
			break;
		case CS_ENDGAME_STATS:
			str = "CS_ENDGAME_STATS";
			break;
		case CS_CHARGETIMES:
			str = "CS_CHARGETIMES";
			break;
		case CS_FILTERCAMS:
			str = "CS_FILTERCAMS";
			break;
		case CS_MODINFO:
			str = "CS_MODINFO";
			break;
		case CS_TEAMRESTRICTIONS:
			str = "CS_TEAMRESTRICTIONS";
			break;
		case CS_SVCVAR:
			str = "CS_SVCVAR";
			break;
		case CS_CONFIGNAME:
			str = "CS_CONFIGNAME";
			break;
		case CS_UPGRADERANGE:
			str = "CS_UPGRADERANGE";
			break;
		case CS_SHADERSTATE:
			str = "CS_SHADERSTATE";
			break;
		default:
			if (i >= CS_MODELS && i < CS_MODELS + MAX_MODELS)
			{
				str = "CS_MODELS";
				break;
			}
			else if (i >= CS_SOUNDS && i < CS_SOUNDS + MAX_SOUNDS)
			{
				str = "CS_SOUNDS";
				break;
			}
			else if (i >= CS_SHADERS && i < CS_SHADERS + MAX_CS_SHADERS)
			{
				str = "CS_SHADERS";
				break;
			}
			else if (i >= CS_SKINS && i < CS_SKINS + MAX_CS_SKINS)
			{
				str = "CS_SKINS";
				break;
			}
			else if (i >= CS_CHARACTERS && i < CS_CHARACTERS + MAX_CHARACTERS)
			{
				str = "CS_CHARACTERS";
				break;
			}
			else if (i >= CS_PLAYERS && i < CS_PLAYERS + MAX_CLIENTS)
			{
				str = "CS_PLAYERS";
				break;
			}
			else if (i >= CS_MULTI_SPAWNTARGETS && i < CS_MULTI_SPAWNTARGETS + MAX_MULTI_SPAWNTARGETS)
			{
				str = "CS_MULTI_SPAWNTARGETS";
				break;
			}
			else if (i >= CS_OID_TRIGGERS && i < CS_OID_TRIGGERS + MAX_OID_TRIGGERS)
			{
				str = "CS_OID_TRIGGERS";
				break;
			}
			else if (i >= CS_OID_DATA && i < CS_OID_DATA + MAX_OID_TRIGGERS)
			{
				str = "CS_OID_DATA";
				break;
			}
			else if (i >= CS_DLIGHTS && i < CS_DLIGHTS + MAX_DLIGHT_CONFIGSTRINGS)
			{
				str = "CS_DLIGHTS";
				break;
			}
			else if (i >= CS_SPLINES && i < CS_SPLINES + MAX_SPLINE_CONFIGSTRINGS)
			{
				str = "CS_SERVERINFO";
				break;
			}
			else if (i >= CS_TAGCONNECTS && i < CS_TAGCONNECTS + MAX_TAGCONNECTS)
			{
				str = "CS_TAGCONNECTS";
				break;
			}
			else if (i >= CS_FIRETEAMS && i < CS_FIRETEAMS + MAX_FIRETEAMS)
			{
				str = "CS_FIRETEAMS";
				break;
			}
			else if (i >= CS_CUSTMOTD && i < CS_CUSTMOTD + MAX_MOTDLINES)
			{
				str = "CS_CUSTMOTD";
				break;
			}
			else if (i >= CS_STRINGS && i < CS_STRINGS + MAX_CSSTRINGS)
			{
				str = "CS_STRINGS";
				break;
			}
			else
			{
				str = "";
			}
			break;
		}

		if (arg1)
		{
			if (valuestr[0] == '*')
			{
				G_Printf("%-4i %-8i %-22s %s\n", i, size, str, cs); // note: this might not print the full content see CS 1 or 2
			}
			else if ((arg1numeric && value == i) || (!arg1numeric && !Q_stricmp(valuestr, str)))
			{
				G_Printf("%-4i %-8i %s\n", i, size, str);
				// value 239 is taken from SBP()
				for (j = 0; j <= (int)(size / (239 - 1)); j++)
				{
					Q_strncpyz(cspart, (char *)&cs[j * (239 - 1)], 239);
					G_Printf("%s", cspart);
				}
				G_Printf("\n");
			}
		}
		else
		{
			G_Printf("%-4i %-8i %s\n", i, size, str);
		}
	}
	G_Printf("--------------------------------------------\nTotal CONFIGSTRING Length: %i\n", total);
}

/**
 * @brief Svcmd_Ref_f
 */
void Svcmd_Ref_f(void)
{
	if (level.fLocalHost)
	{
		return;
	}

	G_ref_cmd(NULL, 0, 0);
}

/**
 * @brief Svcmd_Say_f
 */
qboolean Svcmd_Say_f(void)
{
	if (g_dedicated.integer)
	{
		trap_SendServerCommand(-1, va("cpm \"server: %s\n\"", Q_AddCR(ConcatArgs(1))));
		return qtrue;
	}
	return qfalse;
}

/**
 * @brief Svcmd_Chat_f
 */
qboolean Svcmd_Chat_f(void)
{
	if (g_dedicated.integer)
	{
		// added for rcon/Lua chat
		trap_SendServerCommand(-1, va("chat \"console: %s\"", Q_AddCR(ConcatArgs(1))));
		return qtrue;
	}
	return qfalse;
}

/**
 * @brief Svcmd_Qsay_f
 */
void Svcmd_Qsay_f(void)
{
	trap_SendServerCommand(-1, va("chat \"%s\"", Q_AddCR(ConcatArgs(1))));
}

/**
 * @brief Svcmd_PassVote_f passes the running votes (the vote of all players and the team votes)
 */
static void Svcmd_PassVote_f(void)
{
	level.voteInfo.votePassed = 1;
	level.teamVoteInfo[0].votePassed = 1;
	level.teamVoteInfo[1].votePassed = 1;									  
}

/**
 * @brief Svcmd_CancelVote_f cancels the running votes (the vote of all players and the team votes)
 */
static void Svcmd_CancelVote_f(void)
{
	level.voteInfo.voteCanceled = 1;
	level.teamVoteInfo[0].voteCanceled = 1;
	level.teamVoteInfo[1].voteCanceled = 1;										
}

/**
 * @brief Svcmd_PlayDead_f
 * @details <code>setplaydead \<name|slot\></code>
 *
 * Toggles playing dead (g_playDead) for a player or a bot, mainly to test it with bots.
 * Named differently from the client command "playdead" on purpose: a server console command is
 * checked before the command is forwarded to the server, so the same name would hijack the
 * player's own \playdead when the server runs in the same process as the client.
 */
static void Svcmd_PlayDead_f(void)
{
	char      name[MAX_TOKEN_CHARS];
	char      arg[MAX_TOKEN_CHARS];
	int       pids[MAX_CLIENTS];
	int       matches, i, argc;
	gentity_t *ent;
	qboolean  before;

	argc = trap_Argc();

	if (argc < 2)
	{
		G_Printf("Usage: setplaydead <name|slot>\n");
		return;
	}

	if (!g_playDead.integer)
	{
		G_Printf("setplaydead: g_playDead is disabled\n");
		return;
	}

	// the name may contain spaces, so join all the arguments
	name[0] = '\0';
	for (i = 1; i < argc; i++)
	{
		trap_Argv(i, arg, sizeof(arg));

		if (i > 1)
		{
			Q_strcat(name, sizeof(name), " ");
		}

		Q_strcat(name, sizeof(name), arg);
	}

	matches = G_ClientNumbersFromString(name, pids);
	if (matches == 0)
	{
		G_Printf("setplaydead: no player matching '%s' found\n", name);
		return;
	}

	if (matches > 1)
	{
		G_Printf("setplaydead: more than one player matching '%s', use the slot number instead:\n", name);
		for (i = 0; i < matches; i++)
		{
			G_Printf("%2i : %s^7\n", pids[i], level.clients[pids[i]].pers.netname);
		}
		return;
	}

	ent = &g_entities[pids[0]];

	if (!ent->client)
	{
		return;
	}

	before = (ent->client->ps.eFlags & EF_PLAYDEAD) ? qtrue : qfalse;

	Cmd_PlayDead_f(ent, 0, 0);

	if (((ent->client->ps.eFlags & EF_PLAYDEAD) ? qtrue : qfalse) == before)
	{
		G_Printf("setplaydead: %s^7 can't toggle right now (dead, in limbo, spectator, moving in air or busy)\n", ent->client->pers.netname);
		return;
	}

	G_Printf("setplaydead: %s^7 is %s\n", ent->client->pers.netname, before ? "up again" : "playing dead");
}

/**
 * @var consoleCommandTable
 * @brief Store common console command
 */
static consoleCommandTable_t consoleCommandTable[] =
{
	{ "entitylist",                 Svcmd_EntityList_f            },
	{ "csinfo",                     Svcmd_CSInfo_f                },
	{ "forceteam",                  Svcmd_ForceTeam_f             },
	{ "putteam",                    Svcmd_PutTeam_f               },
	{ "rename",                     Svcmd_Rename_f                },
	{ "putclass",                   Svcmd_PutClass_f              },
	{ "putweapon",                  Svcmd_PutWeapon_f             },
	{ "setplaydead",                Svcmd_PlayDead_f              },
	{ "botlock",                    Svcmd_BotLock_f               },
	{ "game_memory",                Svcmd_GameMem_f               },
	{ "addip",                      Svcmd_AddIP_f                 },
	{ "removeip",                   Svcmd_RemoveIP_f              },
	{ "listip",                     Svcmd_ListIp_f                },
	{ "listmaxlivesip",             PrintMaxLivesGUID             },
	{ "start_match",                Svcmd_StartMatch_f            },
	{ "reset_match",                Svcmd_ResetMatch              },
#ifdef FEATURE_XPSAVE
	{ "reset_xpsave",               Svcmd_ResetXPSave_f           },
#endif
	{ "swap_teams",                 Svcmd_SwapTeams_f             },
	{ "shuffle_teams",              Svcmd_ShuffleTeamsXP          },
	{ "shuffle_teams_norestart",    Svcmd_ShuffleTeamsXPNoRestart },
#ifdef FEATURE_RATING
	{ "shuffle_teams_sr",           Svcmd_ShuffleTeamsSR          },
	{ "shuffle_teams_sr_norestart", Svcmd_ShuffleTeamsSRNoRestart },
#endif
	{ "makeReferee",                G_MakeReferee                 },
	{ "removeReferee",              G_RemoveReferee               },
	{ "makeShoutcaster",            G_makesc_cmd                  },
	{ "removeShoutcaster",          G_removesc_cmd                },
	{ "mute",                       G_MuteClient                  },
	{ "unmute",                     G_UnMuteClient                },
	{ "ban",                        G_PlayerBan                   },
	{ "campaign",                   Svcmd_Campaign_f              },
	{ "listcampaigns",              Svcmd_ListCampaigns_f         },
	{ "revive",                     Svcmd_RevivePlayer            },
	{ "kick",                       Svcmd_Kick_f                  },    // moved from engine
	{ "clientkick",                 Svcmd_Kick_f                  },    // both similar to keep compatibility
#ifdef FEATURE_OMNIBOT
	{ "bot",                        Bot_Interface_ConsoleCommand  },
#endif
	{ "cp",                         Svcmd_CP_f                    },
	{ "reloadConfig",               G_ReloadConfig                },
	{ "loadConfig",                 CC_loadconfig                 },
	{ "sv_cvarempty",               CC_cvarempty                  },
	{ "sv_cvar",                    CC_svcvar                     },
	{ "playsound",                  G_PlaySound_Cmd               },
	{ "playsound_env",              G_PlaySound_Cmd               },
	{ "gib",                        Svcmd_Gib                     },
	{ "die",                        Svcmd_Die                     },
	{ "freeze",                     Svcmd_Freeze                  },
	{ "unfreeze",                   Svcmd_Unfreeze                },
	{ "burn",                       Svcmd_Burn                    },
	{ "pip",                        Svcmd_Pip                     },
	{ "throw",                      Svcmd_Fling                   },
#ifdef ETLEGACY_DEBUG
	{ "ae",                         Svcmd_PlayerAnimEvent         },    //ae <playername> <animEvent>
#endif
	{ "ref",                        Svcmd_Ref_f                   },    // console also gets ref commands
	{ "passvote",                   Svcmd_PassVote_f              },
	{ "cancelvote",                 Svcmd_CancelVote_f            },
	{ "qsay",                       Svcmd_Qsay_f                  },
#ifdef FEATURE_LUA
	{ "gLoadLua",                   Svcmd_LoadLua_f               },
#endif
};

/**
 * @brief ConsoleCommand
 * @return
 */
qboolean ConsoleCommand(void)
{
	char         cmd[MAX_TOKEN_CHARS];
	unsigned int i;

	trap_Argv(0, cmd, sizeof(cmd));

#ifdef FEATURE_LUA
	if (!Q_stricmp(cmd, "lua_status"))
	{
		G_LuaStatus(NULL);
		return qtrue;
	}
	else if (!Q_stricmp(cmd, "lua_restart"))
	{
		G_LuaRestart();
		return qtrue;
	}
	else if (!Q_stricmp(cmd, "lua_shutdown"))
	{
		G_LuaShutdown();
		return qtrue;
	}
	else if (!Q_stricmp(cmd, "lua_init"))
	{
		G_LuaInit();
		return qtrue;
	}
	else if (Q_stricmp(cmd, "lua_api") == 0)
	{
		G_LuaStackDump();
		return qtrue;
	}
	// *LUA* API callbacks
	else if (G_LuaHook_ConsoleCommand(cmd))
	{
		return qtrue;
	}
	else
#endif
	// special cases for chat
	if (Q_stricmp(cmd, "say") == 0)
	{
		return Svcmd_Say_f();
	}
	else if (Q_stricmp(cmd, "chat") == 0)
	{
		return Svcmd_Chat_f();
	}

	for (i = 0; i < sizeof(consoleCommandTable) / sizeof(consoleCommandTable_t); i++)
	{
		if (!Q_stricmp(cmd, consoleCommandTable[i].name))
		{
			consoleCommandTable[i].cmd();
			return qtrue;
		}
	}

	return qfalse;
}
