package Shop::Accounts;

use strict;
use warnings;

use Shop::Repo;
use List::Util qw(first);
require "legacy/helpers.pl";

our $VERSION = '1.02';

use constant DEFAULT_REGION => 'eu';

sub new {
    my ($class, %args) = @_;
    my $self = { id => $args{id}, name => $args{name} };
    return bless $self, $class;
}

sub region {
    return $ENV{SHOP_REGION} // DEFAULT_REGION;
}

sub greet {
    my ($self) = @_;
    return uc(_display_name($self));
}

sub _display_name {
    my ($account) = @_;
    return "hi " . $account->{name};
}

sub find {
    my ($class, $id) = @_;
    my $row = Shop::Repo->find_by_id($id);
    return $class->new(%$row);
}

package Shop::Accounts::Admin;

use parent -norequire, 'Shop::Accounts';

sub greet {
    my ($self) = @_;
    return "admin " . $self->SUPER::greet();
}

1;
