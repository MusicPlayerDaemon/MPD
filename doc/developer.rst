Developer's Manual
##################

Introduction
************

This is a guide for those who wish to hack on the MPD source code.  MPD is an open project, and we are always happy about contributions.  So far, more than 150 people have contributed patches. This document is work in progress.  Most of it may be incomplete yet.  Please help!

Submitting Patches
******************

Submit pull requests on GitHub:
https://github.com/MusicPlayerDaemon/MPD/pulls

Your change should be documented in the commit message, not the pull request
description. Cover the problem, the cause, and how your patch fixes it.

* document your change in the commit message itself, not the pull request description
* cover the problem, the cause, and how your patch fixes it
* every user or developer visible change gets a mention in ``NEWS``
* one change per commit - do not mix refactoring and/or style fixes in with a bug fix
* multiple commits per pull request are okay, we can cherry-pick
* amend commits to address comments and mistakes rather than adding "fixup" commits
* your branch should be rebased, do not merge upstream changes
* every commit in a series must compile
* address all review comments before requesting another review
* do not submit code you have not tested and/or do not understand

Code Style
**********

* indent with tabs (width 8)
* don't write CPP when you can write C++: use inline functions and constexpr instead of macros
* comment your code, document your APIs
* the code should be C++23 compliant, and must compile with :program:`GCC` 12 and :program:`clang` 14
* all code must be exception-safe
* classes and functions names use CamelCase; variables are lower-case with words separated by underscore

Some example code:

.. code-block:: c

    int
    Foo(const char *abc, int xyz)
    {
        if (abc == nullptr) {
                LogWarning("Foo happened!");
                return -1;
        }

        return xyz;
    }


C++ Subset
==========

The following C++ features are not allowed in MPD:

* :code:`<filesystem>` (bloated)
* :code:`<iostream>` (bloated, weird error handling)
* :code:`<regex>` (PCRE is better)


Error handling
==============

If an error occurs, throw a C++ exception, preferably derived from
:code:`std::runtime_error`.  The function's API documentation should
mention that.  If a function cannot throw exceptions, add
:code:`noexcept` to its prototype.

Some parts of MPD use callbacks to report completion; the handler
classes usually have an "error" callback which receives a
:code:`std::exception_ptr`
(e.g. :code:`BufferedSocket::OnSocketError()`).  Wrapping errors in
:code:`std::exception_ptr` allows propagating details about the error
across thread boundaries to the entity which is interested in handling
it (e.g. giving the MPD client details about an I/O error caught by
the decoder thread).

Out-of-memory errors (i.e. :code:`std::bad_alloc`) do not need to be
handled.  Some operating systems such as Linux do not report
out-of-memory to userspace, and instead kill a process to recover.
Even if we know we are out of memory, there is little we can do except
for aborting the process quickly.  Any other attempts to give back
memory may cause page faults on the way which make the situation
worse.

Error conditions which are caused by a bug do not need to be handled
at runtime; instead, use :code:`assert()` to detect them in debug
builds.


git Branches
************

There are two active branches in the git repository:

- the "unstable" branch called ``master`` where new features are
  merged.  This will become the next major release eventually.
- the "stable" branch (currently called ``v0.25.x``) where only bug
  fixes are merged.

Once :program:`MPD` 0.26 is released, a new branch called ``v0.26.x``
will be created for 0.26 bug-fix releases; after that, ``v0.25.x``
will eventually cease to be maintained.

After bug fixes have been added to the "stable" branch, it will be
merged into ``master``.  This ensures that all known bugs are fixed in
all active branches.


Hacking The Source
******************

MPD sources are managed in a git repository on
`Github <https://github.com/MusicPlayerDaemon/>`_.

Always write your code against the latest git:

.. code-block:: none

    git clone https://github.com/MusicPlayerDaemon/MPD.git

If you already have a clone, update it:

.. code-block:: none

    git pull --rebase https://github.com/MusicPlayerDaemon/MPD.git master

You can do without :code:`--rebase`, but we recommend that you rebase
your repository on the "master" repository all the time.

Configure with the option :code:`--werror`.  Enable as many plugins as
possible, to be sure that you don't break any disabled code.

Don't mix several changes in one single patch.  Create a separate patch for every change. Tools like :program:`stgit` help you with that. This way, we can review your patches more easily, and we can pick the patches we like most first.

Basic stgit usage
=================

stgit allows you to create a set of patches and refine all of them: you can go back to any patch at any time, and re-edit it (both the code and the commit message). You can reorder patches and insert new patches at any position. It encourages creating separate patches for tiny changes.

stgit needs to be initialized on a git repository:

.. code-block:: sh

    stg init

Before you edit the code, create a patch:

.. code-block:: sh

    stg new my-patch-name

stgit now asks you for the commit message.

Now edit the code. Once you're finished, you have to "refresh" the patch, i.e. your edits are incorporated into the patch you have created:

.. code-block:: sh

    stg refresh

You may now continue editing the same patch, and refresh it as often as you like. Create more patches, edit and refresh them.

To view the list of patches, type stg series. To go back to a specific patch, type stg goto my-patch-name; now you can re-edit it (don't forget stg refresh when you're finished with that patch).

When the whole patch series is finished, convert stgit patches to git commits:

.. code-block:: sh

    stg commit
