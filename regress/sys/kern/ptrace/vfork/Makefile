# $OpenBSD$

WARNINGS=	yes

PROG=	vfork

REGRESS_TARGETS=	run-vfork run-vfork-done run-vfork-both

run-vfork: ${PROG}
	${.OBJDIR}/${PROG} -v
run-vfork-done: ${PROG}
	${.OBJDIR}/${PROG} -d
run-vfork-both: ${PROG}
	${.OBJDIR}/${PROG} -vd

.include <bsd.regress.mk>
