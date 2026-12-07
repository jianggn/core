/*
 * Copyright (C) 2005-2011 MaNGOS <http://getmangos.com/>
 * Copyright (C) 2009-2011 MaNGOSZero <https://github.com/mangos/zero>
 * Copyright (C) 2011-2016 Nostalrius <https://nostalrius.org>
 * Copyright (C) 2016-2017 Elysium Project <https://github.com/elysium-project>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#include "ThreatManager.h"
#include "Creature.h"
#include "CreatureAI.h"
#include "Map.h"
#include "Player.h"
#include "ObjectAccessor.h"
#include "UnitEvents.h"
#include "TargetedMovementGenerator.h"

//==============================================================
//================= ThreatCalcHelper ===========================
//==============================================================

float ThreatCalcHelper::CalcThreat(Unit* pHatedUnit, float threat, bool crit, SpellSchoolMask schoolMask, SpellEntry const* pThreatSpell)
{
    // all flat mods applied early
    if (!threat)
        return 0.0f;

    if (pThreatSpell)
    {
        if (Player* modOwner = pHatedUnit->GetSpellModOwner())
            modOwner->ApplySpellMod(pThreatSpell->Id, SPELLMOD_THREAT, threat);

        if (crit)
            threat *= pHatedUnit->GetTotalAuraMultiplierByMiscMask(SPELL_AURA_MOD_CRITICAL_THREAT, schoolMask);
    }

    threat = pHatedUnit->ApplyTotalThreatModifier(threat, schoolMask);
    return threat;
}

//============================================================
//================= HostileReference ==========================
//============================================================

HostileReference::HostileReference(Unit* pUnit, ThreatManager *pThreatManager, float threat)
{
    iThreat = threat;
    iTempThreatModifyer = 0.0f;
    link(pUnit, pThreatManager);
    iUnitGuid = pUnit->GetObjectGuid();
    iOnline = true;
    iAccessible = true;
}

//============================================================
// Tell our refTo (target) object that we have a link
void HostileReference::targetObjectBuildLink()
{
    getTarget()->AddHatedBy(this);
}

//============================================================
// Tell our refTo (taget) object, that the link is cut
void HostileReference::targetObjectDestroyLink()
{
    getTarget()->RemoveHatedBy(this);
}

//============================================================
// Tell our refFrom (source) object, that the link is cut (Target destroyed)

void HostileReference::sourceObjectDestroyLink()
{
    setOnlineOfflineState(false);
}

//============================================================
// Inform the source, that the status of the reference changed

void HostileReference::fireStatusChanged(ThreatRefStatusChangeEvent& pThreatRefStatusChangeEvent)
{
    if (getSource())
        getSource()->processThreatEvent(&pThreatRefStatusChangeEvent);
}

//============================================================

void HostileReference::addThreat(float pMod)
{
    iThreat += pMod;
    if (iThreat < 0)
        iThreat = 0;

    // the threat is changed. Source and target unit have to be availabe
    // if the link was cut before relink it again
    if (!isOnline())
        updateOnlineStatus();
    if (pMod != 0.0f)
    {
        ThreatRefStatusChangeEvent event(UEV_THREAT_REF_THREAT_CHANGE, this, pMod);
        fireStatusChanged(event);
    }

    if (isValid() && pMod >= 0)
    {
        Unit* pVictimOwner = getTarget()->GetOwner();
        if (pVictimOwner && pVictimOwner->IsTargetableBy(getSource()->getOwner()))
            getSource()->addThreat(pVictimOwner, 0.0f);     // create a threat to the owner of a pet, if the pet attacks
    }
}

//============================================================
// check, if source can reach target and set the status

void HostileReference::updateOnlineStatus()
{
    bool online = false;
    bool accessible = false;

    if (!isValid())
    {
        if (Unit* target = ObjectAccessor::GetUnit(*getSourceUnit(), getUnitGuid()))
            link(target, getSource());
    }
    // only check for online status if
    // ref is valid
    // target is no player or not gamemaster
    // target is not in flight
    if (isValid() &&
            (getTarget()->GetTypeId() != TYPEID_PLAYER || !((Player*)getTarget())->IsGameMaster()) &&
            !getTarget()->IsTaxiFlying())
        online = true;

    setAccessibleState(accessible);
    setOnlineOfflineState(online);
}

//============================================================
// set the status and fire the event on status change

void HostileReference::setOnlineOfflineState(bool pIsOnline)
{
    if (iOnline != pIsOnline)
    {
        iOnline = pIsOnline;
        if (!iOnline)
            setAccessibleState(false);                      // if not online that not accessable as well

        ThreatRefStatusChangeEvent event(UEV_THREAT_REF_ONLINE_STATUS, this);
        fireStatusChanged(event);
    }
}

//============================================================

void HostileReference::setAccessibleState(bool pIsAccessible)
{
    if (iAccessible != pIsAccessible)
    {
        iAccessible = pIsAccessible;

        ThreatRefStatusChangeEvent event(UEV_THREAT_REF_ASSECCIBLE_STATUS, this);
        fireStatusChanged(event);
    }
}

//============================================================
// prepare the reference for deleting
// this is called be the target

void HostileReference::removeReference()
{
    invalidate();

    ThreatRefStatusChangeEvent event(UEV_THREAT_REF_REMOVE_FROM_LIST, this);
    fireStatusChanged(event);
}

//============================================================

Unit* HostileReference::getSourceUnit()
{
    return (getSource()->getOwner());
}

//============================================================
//================ ThreatContainer ===========================
//============================================================

void ThreatContainer::clearReferences()
{
    for (ThreatList::const_iterator i = iThreatList.begin(); i != iThreatList.end(); ++i)
    {
        (*i)->unlink();
        delete(*i);
    }
    iThreatList.clear();
}

//============================================================
// Return the HostileReference or nullptr if not found
HostileReference* ThreatContainer::getReferenceByTarget(Unit* pVictim)
{
    if (!pVictim)
        return nullptr;

    HostileReference* result = nullptr;
    ObjectGuid guid = pVictim->GetObjectGuid();
    for (const auto i : iThreatList)
    {
        if (i->getUnitGuid() == guid)
        {
            result = i;
            break;
        }
    }

    return result;
}

//============================================================
// Add the threat, if we find the reference

HostileReference* ThreatContainer::addThreat(Unit* pVictim, float threat)
{
    if (!pVictim)
        return nullptr;

    HostileReference* ref = getReferenceByTarget(pVictim);
    if (ref)
        ref->addThreat(threat);
    return ref;
}

//============================================================

void ThreatContainer::modifyThreatPercent(Unit* pVictim, int32 pPercent)
{
    if (HostileReference* ref = getReferenceByTarget(pVictim))
    {
        if (pPercent < -100)
        {
            ref->removeReference();
            delete ref;
        }
        else
            ref->addThreatPercent(pPercent);
    }
}

//============================================================

bool HostileReferenceSortPredicate(HostileReference const* lhs, HostileReference const* rhs)
{
    // std::list::sort ordering predicate must be: (Pred(x,y)&&Pred(y,x))==false
    return lhs->getThreat() > rhs->getThreat();             // reverse sorting
}

//============================================================
// Check if the list is dirty and sort if necessary

void ThreatContainer::update()
{
    if (iDirty && iThreatList.size() > 1)
        iThreatList.sort(HostileReferenceSortPredicate);
    iDirty = false;
}

//============================================================
// return the next best victim
// could be the current victim

HostileReference* ThreatContainer::selectNextVictim(Creature* pAttacker, HostileReference* pCurrentVictim)
{
    if (!pAttacker)
        return nullptr;

    HostileReference* currentRef = nullptr;
    bool found = false;
    bool allowLowPriorityTargets = false;
    bool attackerImmobilized = pAttacker->HasUnitState(UNIT_STATE_CAN_NOT_MOVE);

    for (int attempt = 0; attempt < 2 && !found; ++attempt)
    {
        if (attempt) // Second attempt
            allowLowPriorityTargets = true;

        for (ThreatList::const_iterator iter = iThreatList.begin(); iter != iThreatList.end() && !found;)
        {
            currentRef = (*iter);

            Unit* target = currentRef->getTarget();
            MANGOS_ASSERT(target);                              // if the ref has status online the target must be there !

            bool outOfThreatArea = pAttacker->IsOutOfThreatArea(target);
            bool validAttackTarget = pAttacker->IsValidAttackTarget(target);

            if (outOfThreatArea)
                return nullptr;

            if (!validAttackTarget)
            {
                if (currentRef == pCurrentVictim)
                    pCurrentVictim = nullptr;
                ++iter;
                continue;
            }

            // Skip this unit if low priority
            if (!allowLowPriorityTargets)
            {
                float attackDistance = pAttacker->GetMaxChaseDistance(target);
                // second choice targets are: immune to attacker's autoattack damage school / is secondary threat target (fear, gouge etc) /
                // is outside of attacker's caster chase distance if rooted caster / is unreachable by attacker's melee attacks if rooted melee.
                if ( target->IsImmuneToDamage(pAttacker->GetMeleeDamageSchoolMask()) || target->IsSecondaryThreatTarget() ||
                   ( attackerImmobilized && pAttacker->HasDistanceCasterMovement() &&!target->IsWithinDist(pAttacker, attackDistance, true, SizeFactor::None)) ||
                   ( attackerImmobilized && !pAttacker->CanReachWithMeleeAutoAttack(target)))
                {
                    // current victim is a second choice target, so don't compare threat with it below
                    if (currentRef == pCurrentVictim)
                        pCurrentVictim = nullptr;
                    ++iter;
                    continue;
                }
            }

            if (pCurrentVictim)                             // select 1.3/1.1 better target in comparison current target
            {
                // list sorted and and we check current target, then this is best case
                if (pCurrentVictim == currentRef || currentRef->getThreat() <= 1.1f * pCurrentVictim->getThreat())
                {
                    currentRef = pCurrentVictim;            // for second case
                    found = true;
                    break;
                }

                if ((currentRef->getThreat() > 1.3f * pCurrentVictim->getThreat()) ||
                    (currentRef->getThreat() > 1.1f * pCurrentVictim->getThreat() && pAttacker->CanReachWithMeleeAutoAttack(target)))
                {
                    //implement 110% threat rule for targets in melee range
                    found = true;                           //and 130% rule for targets in ranged distances
                    break;                                  //for selecting alive targets
                }
            }
            else                                            // select any
            {
                found = true;
                break;
            }
            ++iter;
        }
    }
    if (!found)
        currentRef = nullptr;

    return currentRef;
}

//============================================================
//=================== ThreatManager ==========================
//============================================================

ThreatManager::ThreatManager(Unit* owner) : iCurrentVictim(nullptr), iOwner(owner)
{
}

//============================================================

void ThreatManager::clearReferences()
{
    iThreatContainer.clearReferences();
    iThreatOfflineContainer.clearReferences();
    iCurrentVictim = nullptr;
}

//============================================================

void ThreatManager::addThreat(Unit* pVictim, float threat, bool crit, SpellSchoolMask schoolMask, SpellEntry const* pThreatSpell, bool isAssistThreat)
{
    //function deals with adding threat and adding players and pets into ThreatList
    //mobs, NPCs, guards have ThreatList and HateOfflineList
    //players and pets have only InHateListOf
    //HateOfflineList is used co contain unattackable victims (in-flight, in-water, GM etc.)

    // not to self
    if (pVictim == getOwner())
        return;

    // not to GM
    if (!pVictim || (pVictim->GetTypeId() == TYPEID_PLAYER && ((Player*)pVictim)->IsGameMaster()))
        return;

    // not to dead and not for dead
    if (!pVictim->IsAlive() || !getOwner()->IsAlive())
        return;

    // mod spell no threat
    if (pThreatSpell && (pThreatSpell->Id == 34002 ||
                         pThreatSpell->Id == 34011 ||
                         pThreatSpell->Id == 34012 ||
                         pThreatSpell->Id == 34013 ||
                         pThreatSpell->Id == 34014 ||
                         pThreatSpell->Id == 34015 ||
                         pThreatSpell->Id == 34017 ||
                         pThreatSpell->Id == 34020 ||
                         pThreatSpell->Id == 34021 ||
                         pThreatSpell->Id == 34022 ||
                         pThreatSpell->Id == 34023 ||
                         pThreatSpell->Id == 34024 ||
                         pThreatSpell->Id == 34025 ||
                         pThreatSpell->Id == 34026 ||
                         pThreatSpell->Id == 34028 ||
                         pThreatSpell->Id == 34037 ||
                         pThreatSpell->Id == 34038 ||
                         pThreatSpell->Id == 34039 ||
                         pThreatSpell->Id == 34040 ||
                         pThreatSpell->Id == 34041 ||
                         pThreatSpell->Id == 34042 ||
                         pThreatSpell->Id == 34048 ||
                         pThreatSpell->Id == 34049 ||
                         pThreatSpell->Id == 34060 ||
                         pThreatSpell->Id == 34061 ||
                         pThreatSpell->Id == 34062 ||
                         pThreatSpell->Id == 34064 ||
                         pThreatSpell->Id == 34068 ||
                         pThreatSpell->Id == 34069 ||
                         pThreatSpell->Id == 34090 ||
                         pThreatSpell->Id == 34091 ||
                         pThreatSpell->Id == 34099 ||
                         pThreatSpell->Id == 34105 ||
                         pThreatSpell->Id == 34107 ||
                         pThreatSpell->Id == 34111 ||
                         pThreatSpell->Id == 34112 ||
                         pThreatSpell->Id == 34116 ||
                         pThreatSpell->Id == 34117 ||
                         pThreatSpell->Id == 34123 ||
                         pThreatSpell->Id == 34125 ||
                         pThreatSpell->Id == 34150 ||
                         pThreatSpell->Id == 34171 ||
                         pThreatSpell->Id == 34176 ||
                         pThreatSpell->Id == 34194 ||
                         pThreatSpell->Id == 34198 ||
                         pThreatSpell->Id == 34200 ||
                         pThreatSpell->Id == 34207 ||
                         pThreatSpell->Id == 34299 ||
                         pThreatSpell->Id == 34304 ||
                         pThreatSpell->Id == 34305 ||
                         pThreatSpell->Id == 34306 ||
                         pThreatSpell->Id == 34307 ||
                         pThreatSpell->Id == 34308 ||
                         pThreatSpell->Id == 34309 ||
                         pThreatSpell->Id == 34312 ||
                         pThreatSpell->Id == 34328 ||
                         pThreatSpell->Id == 34342 ||
                         pThreatSpell->Id == 34352 ||
                         pThreatSpell->Id == 17809 ||
                         pThreatSpell->Id == 17933 ||
                         pThreatSpell->Id == 17934 ||
                         pThreatSpell->Id == 17935 ||
                         pThreatSpell->Id == 27860 ||
                         pThreatSpell->Id == 34475 ||
                         pThreatSpell->Id == 34480 ||
                         pThreatSpell->Id == 34509 ||
                         pThreatSpell->Id == 34514 ||
                         pThreatSpell->Id == 34522 ||
                         pThreatSpell->Id == 34530 ||
                         pThreatSpell->Id == 34543 ||
                         pThreatSpell->Id == 34570 ||
                         pThreatSpell->Id == 34571 ||
                         pThreatSpell->Id == 34666 ||
                         pThreatSpell->Id == 34324 ||
                         pThreatSpell->Id == 34673 ||
                         pThreatSpell->Id == 34679))
        return;

    // Master Demonologist rank 5
    // IMP - Firebolt no threat if owner has aura 34533
    // VOIDWALKER - Heartstopper Aura causes threat
    if (pThreatSpell && (pThreatSpell->Id == 3110 || pThreatSpell->Id == 7799 || pThreatSpell->Id == 7800 || pThreatSpell->Id == 7801 || pThreatSpell->Id == 7802 || pThreatSpell->Id == 11762 || pThreatSpell->Id == 11763))
    {
        if (pVictim->HasAura(23829))
            if (Player* pOwner = ::ToPlayer(pVictim->GetOwner()))
                if (pOwner->HasAura(34533))
                    return;
    }
    else if (pThreatSpell && pThreatSpell->Id == 34528)
    {
        if (!pVictim->HasAura(23844))
            return;
    }

    MANGOS_ASSERT(getOwner()->GetTypeId() == TYPEID_UNIT);

    // don't add assist threat to targets under hard CC
    // check for fear, blind, freezing trap, reckless charge, banish, etc.
    if (isAssistThreat)
    {
        if (getOwner()->HasUnitState(UNIT_STATE_CONFUSED | UNIT_STATE_FLEEING | UNIT_STATE_ISOLATED) ||
            (getOwner()->HasUnitState(UNIT_STATE_STUNNED) && getOwner()->HasBreakableByDamageAuraType(SPELL_AURA_MOD_STUN, 0)))
        {
            threat = 0.0f;
        }
    }

    // Voidwalker - Torment : add 12.5% max health threat
    if (pThreatSpell && (pThreatSpell->Id == 3716 ||
                         pThreatSpell->Id == 7809 ||
                         pThreatSpell->Id == 7810 ||
                         pThreatSpell->Id == 7811 ||
                         pThreatSpell->Id == 11774 ||
                         pThreatSpell->Id == 11775))
    {
        if (Player* pOwner = ::ToPlayer(pVictim->GetOwner()))
        {
            if (pOwner->HasAura(18705))
            {
                threat += pVictim->GetMaxHealth()*0.125*1.10;
            }
            else if (pOwner->HasAura(18706))
            {
                threat += pVictim->GetMaxHealth()*0.125*1.20;
            }
            else if (pOwner->HasAura(18707))
            {
                threat += pVictim->GetMaxHealth()*0.125*1.30;
            }
            else
            {
                threat += pVictim->GetMaxHealth()*0.125;
            }
        }
    }
    // Voidwalker - Suffering : add 25% max health threat
    else if (pThreatSpell && (pThreatSpell->Id == 17735 ||
                              pThreatSpell->Id == 17750 ||
                              pThreatSpell->Id == 17751 ||
                              pThreatSpell->Id == 17752))
    {
        if (Player* pOwner = ::ToPlayer(pVictim->GetOwner()))
        {
            if (pOwner->HasAura(18705))
            {
                threat += pVictim->GetMaxHealth()*0.25*1.10;
            }
            else if (pOwner->HasAura(18706))
            {
                threat += pVictim->GetMaxHealth()*0.25*1.20;
            }
            else if (pOwner->HasAura(18707))
            {
                threat += pVictim->GetMaxHealth()*0.25*1.30;
            }
            else
            {
                threat += pVictim->GetMaxHealth()*0.25;
            }
        }
    }
    // Succubus - Soothing Kiss : subtract 15% max mana threat
    else if (pThreatSpell && (pThreatSpell->Id == 6360 ||
                              pThreatSpell->Id == 7813 ||
                              pThreatSpell->Id == 11784 ||
                              pThreatSpell->Id == 11785))
    {
        if (Player* pOwner = ::ToPlayer(pVictim->GetOwner()))
        {
            if (pOwner->HasAura(18754))
            {
                threat -= pVictim->GetMaxPower(POWER_MANA)*0.15*1.10;
            }
            else if (pOwner->HasAura(18755))
            {
                threat -= pVictim->GetMaxPower(POWER_MANA)*0.15*1.20;
            }
            else if (pOwner->HasAura(18756))
            {
                threat -= pVictim->GetMaxPower(POWER_MANA)*0.15*1.30;
            }
            else
            {
                threat -= pVictim->GetMaxPower(POWER_MANA)*0.15;
            }
        }
    }
    // Felhunter - Tainted Blood : add 7.5% max mana threat
    else if (pThreatSpell && (pThreatSpell->Id == 19479 ||
                              pThreatSpell->Id == 19652 ||
                              pThreatSpell->Id == 19653 ||
                              pThreatSpell->Id == 19654))
    {
        threat += pVictim->GetMaxPower(POWER_MANA)*0.075;
    }
    // Hunter's Pet - Growl : add 10% max health threat
    else if (pThreatSpell && (pThreatSpell->Id == 2649 ||
                              pThreatSpell->Id == 14916 ||
                              pThreatSpell->Id == 14917 ||
                              pThreatSpell->Id == 14918 ||
                              pThreatSpell->Id == 14919 ||
                              pThreatSpell->Id == 14920 ||
                              pThreatSpell->Id == 14921))
    {
        threat += pVictim->GetMaxHealth()*0.1;
    }
    // Druid - Cower :
    // rank1 : 8998
    // rank2 : 9000
    // rank3 : 9892
    // Rogue - Feint
    // rank1 : 1966
    // rank2 : 6768
    // rank3 : 8637
    // rank4 : 11303
    // rank5 : 25302
    // subtract 50% melee attackpower
    else if (pThreatSpell && (pThreatSpell->Id == 8998 ||
                              pThreatSpell->Id == 9000 ||
                              pThreatSpell->Id == 9892 ||
                              pThreatSpell->Id == 1966 ||
                              pThreatSpell->Id == 6768 ||
                              pThreatSpell->Id == 8637 ||
                              pThreatSpell->Id == 11303 ||
                              pThreatSpell->Id == 25302))
    {
        threat -= pVictim->GetTotalAttackPowerValue(BASE_ATTACK)*0.5;
    }
    // Hunter - Disengage :
    // rank1 : 781
    // rank2 : 14272
    // rank3 : 14273
    // subtract 50% range attackpower
    else if (pThreatSpell && (pThreatSpell->Id == 781 ||
                              pThreatSpell->Id == 14272 ||
                              pThreatSpell->Id == 14273))
    {
        threat -= pVictim->GetTotalAttackPowerValue(RANGED_ATTACK)*0.5;
    }

    float totalThreat = ThreatCalcHelper::CalcThreat(pVictim, threat, crit, schoolMask, pThreatSpell);
    addThreatDirectly(pVictim, totalThreat, pThreatSpell && pThreatSpell->HasAttribute(SPELL_ATTR_EX_NO_THREAT));
}

void ThreatManager::addThreatDirectly(Unit* pVictim, float threat, bool noNew)
{
    if (!pVictim || pVictim == getOwner() || !pVictim->IsAlive() || !pVictim->IsInMap(getOwner()))
        return;

    HostileReference* ref = iThreatContainer.addThreat(pVictim, threat);
    // Ref is not in the online refs, search the offline refs next
    if (!ref)
        ref = iThreatOfflineContainer.addThreat(pVictim, threat);

    // there was no ref => create a new one
    if (!ref && !noNew)
    {
        // threat has to be 0 here
        HostileReference* hostileReference = new HostileReference(pVictim, this, 0);
        iThreatContainer.addReference(hostileReference);
        hostileReference->addThreat(threat);                // now we add the real threat
        if (pVictim->GetTypeId() == TYPEID_PLAYER && ((Player*)pVictim)->IsGameMaster())
            hostileReference->setOnlineOfflineState(false); // GM is always offline
    }
}

//============================================================

void ThreatManager::modifyThreatPercent(Unit* pVictim, int32 pPercent)
{
    iThreatContainer.modifyThreatPercent(pVictim, pPercent);
}

//============================================================

Unit* ThreatManager::getHostileTarget()
{
    iThreatContainer.update();
    HostileReference* nextVictim = iThreatContainer.selectNextVictim((Creature*) getOwner(), getCurrentVictim());
    setCurrentVictim(nextVictim);
    return getCurrentVictim() != nullptr ? getCurrentVictim()->getTarget() : nullptr;
}

//============================================================

float ThreatManager::getThreat(Unit* pVictim, bool pAlsoSearchOfflineList)
{
    float threat = 0.0f;
    HostileReference* ref = iThreatContainer.getReferenceByTarget(pVictim);
    if (!ref && pAlsoSearchOfflineList)
        ref = iThreatOfflineContainer.getReferenceByTarget(pVictim);
    if (ref)
        threat = ref->getThreat();
    return threat;
}

//============================================================

void ThreatManager::tauntApply(Unit* pTaunter)
{
    if (HostileReference* ref = iThreatContainer.getReferenceByTarget(pTaunter))
    {
        if (getCurrentVictim() && (ref->getThreat() < getCurrentVictim()->getThreat()))
        {
            // Ok, temp threat is unused
            if (ref->getTempThreatModifyer() == 0.0f)
                ref->setTempThreat(getCurrentVictim()->getThreat());
        }
    }
}

//============================================================

void ThreatManager::tauntFadeOut(Unit* pTaunter)
{
    if (HostileReference* ref = iThreatContainer.getReferenceByTarget(pTaunter))
        ref->resetTempThreat();
}

//============================================================

void ThreatManager::setCurrentVictim(HostileReference* pHostileReference)
{
    iCurrentVictim = pHostileReference;
}

//============================================================
// The hated unit is gone, dead or deleted
// return true, if the event is consumed

void ThreatManager::processThreatEvent(ThreatRefStatusChangeEvent* threatRefStatusChangeEvent)
{
    threatRefStatusChangeEvent->setThreatManager(this);     // now we can set the threat manager

    HostileReference* hostileReference = threatRefStatusChangeEvent->getReference();

    switch (threatRefStatusChangeEvent->getType())
    {
        case UEV_THREAT_REF_THREAT_CHANGE:
            if ((getCurrentVictim() == hostileReference && threatRefStatusChangeEvent->getFValue() < 0.0f) ||
                    (getCurrentVictim() != hostileReference && threatRefStatusChangeEvent->getFValue() > 0.0f))
                setDirty(true);                             // the order in the threat list might have changed
            break;
        case UEV_THREAT_REF_ONLINE_STATUS:
            if (!hostileReference->isOnline())
            {
                if (hostileReference == getCurrentVictim())
                {
                    setCurrentVictim(nullptr);
                    setDirty(true);
                }
                iThreatContainer.remove(hostileReference);
                iThreatOfflineContainer.addReference(hostileReference);
            }
            else
            {
                if (getCurrentVictim() && hostileReference->getThreat() > (1.1f * getCurrentVictim()->getThreat()))
                    setDirty(true);
                iThreatContainer.addReference(hostileReference);
                iThreatOfflineContainer.remove(hostileReference);
            }
            break;
        case UEV_THREAT_REF_REMOVE_FROM_LIST:
            if (hostileReference == getCurrentVictim())
            {
                setCurrentVictim(nullptr);
                setDirty(true);
            }
            if (hostileReference->isOnline())
                iThreatContainer.remove(hostileReference);
            else
                iThreatOfflineContainer.remove(hostileReference);
            break;
    }
}

void ThreatManager::setCurrentVictimIfCan(Unit* pVictim)
{
    if (HostileReference* pHRef = iThreatContainer.getReferenceByTarget(pVictim))
    {
        setCurrentVictim(pHRef);
    }
}
