# Network Designer: how a team draws one network together

_Level: presentation · Analysis 3 of `D:/proj/NetTeamSessionMgr/backend` · Generated 2026-11-22T18:53:54+00:00_

## What the server is for

Network Designer is a drawing tool, a bit like Visio, that teams use to draw computer networks together. This project is the shared brain behind it. When you move a router on your screen, the server checks that nobody else is editing it, saves the change and tells every colleague's app straight away.

It works like a library desk. You check out a drawing element before you change it and give it back when you are done, so two people never overwrite each other.

## The big picture

The server is built from a few cooperating parts. A front door signs people in. A strict message language keeps requests tidy. A switchboard delivers news to everyone. An editing rulebook decides who may change what. Supporting parts handle accounts, shape palettes, validation checklists and pages. Behind them sit the database and tools for administrators and testers.

**The big picture**

```mermaid
flowchart TD
  you[Your Network Designer app] <-->|live connection| door[The front door]
  door --> lang[A strict shared language]
  door --> acc[Accounts and sign-in]
  lang --> rules[The editing rulebook]
  lang --> lists[Shapes palette, validation checklist, pages and layers]
  rules --> board[The switchboard]
  lists --> board
  board -->|tells every colleague| you
  rules --> store[(Where the drawing is stored)]
  lists --> store
  acc --> store
```

## The front door

The front door of the server. It checks who you are when you sign in, makes sure you are connected from only one app at a time, gives your app a full copy of the current drawing, and then listens for your changes.

## A strict shared language

The server and the apps speak a strict, written-down language. Every message is checked against its expected shape before anything happens, and anything malformed gets a clear error back instead of corrupting the drawing.

## The switchboard

A switchboard. When anything changes, the server puts the news into every connected person's mailbox at once, and each mailbox is delivered in order, so everyone sees the same sequence of changes.

## The editing rulebook

The rulebook for editing. You must 'check out' a shape before changing it; checking out a group box also checks out everything in it; deleting a device also removes its cables; and if someone changed a shape after you last saw it, your undo is refused instead of silently erasing their work. Check-outs expire by themselves if an app crashes.

## Accounts and sign-in

Sign-up and sign-in. Passwords are never stored, only a scrambled fingerprint that is slow to guess. After signing in your app receives a temporary pass (valid for a week) that it shows each time it connects. Too many wrong passwords in a row pause further attempts for a few minutes.

## Shapes palette

Your personal Shapes palette and the team's shared one. You can add your own device types with pre-filled fields (for example a switch that always has a 'VLAN' field). Your personal palette follows you to any computer; the shared one is the same for everyone.

## Validation checklist

The team's checklist for a healthy network: duplicate IP addresses, invalid addresses, devices with no cable, ports overloaded. Everyone shares the same checklist, and when one person changes it, everyone's warnings update.

## Pages and layers

A drawing can have several sheets (pages), like tabs in a spreadsheet, and each sheet has layers you can hide, lock or exclude from printing. Everyone sees the same pages; a page can be removed only when it is empty, and the last page always stays.

## How the drawing is stored

How the drawing is stored: a table of shapes, a table of cables between shapes, and tables for accounts, palettes, checklists and pages. Upgrades are written so they can safely run again and again.

## Administration tools

Tools for whoever runs the team server: start a new project drawing, take a backup, restore yesterday's state, or add and disable user accounts.

## Test bench and automatic checks

A test bench: it builds a fake company network with thousands of devices and measures how quickly the server reacts when people open the drawing, grab devices and drag them around.

An automatic checklist the developers run to prove that two people grabbing the same shape, crashes, and big pastes all behave correctly.

## Design principle: borrow with a timer

Like borrowing a book: while you have it, nobody else can write in it, and if you forget to return it, it returns itself after half a minute.

## Design principle: everyone queues in the same order

Everyone queues for things in the same agreed order, so two people can never block each other forever.

## Design principle: check you have the latest version

Before saving, the server checks that you are changing the latest version. If a colleague changed it in the meantime, your change (or undo) is refused instead of erasing theirs.

## Design principle: grab the whole group

Grabbing a group box automatically grabs everything inside it, and deleting a device also deletes its cables.

## Design principle: announce every saved change

Like a group chat for the drawing: every saved change is announced to everyone.

## Design principle: one delivery line per person

Each person has their own delivery line, so a slow connection does not hold up everyone else.

## Design principle: full copy first, then only changes

When you open the drawing you get a full copy, and from then on only the changes.

## Design principle: resend short lists whole

For short lists like the checklist or page tabs, everyone simply gets a fresh full copy after each change.

## Design principle: one clerk per request type

Each kind of request has its own form and its own clerk; the server reads the form's title and passes it to the right clerk.

## Design principle: always explain a refusal

When something is not allowed, the server always explains why with a clear code and message.

## Design principle: safe, repeatable upgrades

The server upgrades its own storage when it starts, and doing it twice does no harm.

## Signing in and opening the drawing

You sign in, the server checks your password and your app receives a pass. The app connects, shows the pass, and the server sends back a full copy of the drawing. From then on only changes travel.

**Signing in and opening the drawing**

```mermaid
sequenceDiagram
  participant You as Your app
  participant S as Server
  participant DB as Database
  You->>S: Sign in with password
  S->>DB: Check fingerprint
  S-->>You: Temporary pass
  You->>S: Connect with pass
  S->>DB: Read the whole drawing
  S-->>You: Full copy of the drawing
```

## Check out, edit, give back

You grab a shape, drag it, and release it. Colleagues see each move live. The shape is locked for them until you let go.

**Check out, edit, give back**

```mermaid
sequenceDiagram
  participant You
  participant S as Server
  participant Team as Colleagues
  You->>S: Check out shape
  S-->>Team: Shape is taken by you
  You->>S: Move shape
  S-->>Team: Shape moved
  You->>S: Give shape back
  S-->>Team: Shape is free
```

## Deleting a group and importing in bulk

Deleting a building box first checks out everything inside it and its cables. If a colleague is editing any of them, the delete is refused and nothing changes. Otherwise it all disappears in one step. Imports and pastes work the same way: all shapes are added in one go, and a single Undo removes them again.

**Deleting a group**

```mermaid
flowchart TD
  A[Request delete of a box] --> B[Find everything inside and all cables]
  B --> C{Can all be checked out?}
  C -- No, a colleague is editing --> D[Refuse and say who]
  C -- Yes --> E[Remove everything in one step]
  E --> F[Tell everyone]
```

## Crash cleanup and shared lists

If a laptop crashes, its check-outs expire within about half a minute and the shapes become free. For shared lists such as the checklist or page tabs, every change is followed by a fresh full copy sent to everyone.

**Crash cleanup**

```mermaid
flowchart TD
  A[App crashes mid-edit] --> B[Connection drops]
  B --> C[Server frees its check-outs]
  A --> D[Or the timer runs out in about 30 seconds]
  C --> E[Shapes are free for colleagues]
  D --> E
```

## User story: a new team member joins

You create an account, and the shared drawing opens with a ready-made palette of network devices.

## User story: dragging a device while colleagues watch

You drag a switch; your colleagues see it move live and cannot grab it until you let go.

## User story: two people reach for the same shape

If you and a colleague reach for the same device, one of you gets it and the other sees who is editing it.

## User story: undo after a colleague's change

Your Undo only undoes your own work and never wipes out a colleague's newer change.

## User story: deleting a whole site

Deleting a building box removes everything inside it and all its cables in one step, unless a colleague is still editing one of them.

## User story: importing thousands of shapes

Importing a Visio file adds all of its shapes in one go, and one Undo removes them again.

## User story: a laptop crashes

If someone's computer crashes, the shapes they were editing are freed automatically within about half a minute.

## User story: the team lead changes the rules

The team lead turns on 'devices in different subnets'; everyone's problem list updates at once.

## User story: curating the shared palette

Someone adds the company's standard firewall model to the shared palette, and it appears for everyone.

## User story: pages and layers

You add a page for the second floor and hide the 'cabling' layer; colleagues see the new page tab.

## User story: the administrator

The administrator starts a fresh drawing for a new project, takes a nightly backup, and adds or blocks accounts.

## What the user sees

- You drag a switch. Colleagues see it slide across their screens, and the switch is locked for them while you hold it.
- A colleague tries to grab the same switch. They get a message naming you as the editor.
- You press Undo after a colleague moved the shape. The undo is refused and your colleague's work stays.
- You paste a large Visio import. It arrives as one step and one Undo removes it.
- The team lead enables a rule. Everyone's problem list refreshes at once.

## Speed and known limits

The design aims to stay responsive with thousands of shapes. Bulk operations work on many objects in a single database step, and each person has their own delivery line so a slow connection does not hold others back. A test bench measures opening the drawing, grabbing and dragging with a fake company network.

Known limits:
- A very large bulk edit, above roughly five thousand shapes, can flood the delivery lines and disconnect everyone.
- Opening the drawing sends the whole drawing.
- Checking whether a page is empty gets slower as the drawing grows.
- Login throttling and the connection room live in one server's memory only.
- Disabling an account does not close that person's open session.

## How it all fits together

A front door identifies people, a strict language keeps requests clean, and a switchboard tells everyone what happened. The editing rulebook uses check-outs with timers, a shared queuing order and version checks, so teams can work on one drawing without overwriting each other. Palettes, checklists and pages are shared the same way. Administrators and a test bench keep the system maintainable. Together these parts deliver a shared drawing that stays consistent for everyone.
